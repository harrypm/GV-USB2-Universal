#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause
#
# Build a static libusb 1.0.30 with packaging/windows/libusb-1.0.30-composite-subapi.patch
# for the Windows build (MSYS2 UCRT64 shell).
#
# Why: the GV-USB2 needs libusbK on Interface 0 (WinUSB refuses to start there:
# the default setting declares an interrupt endpoint with wMaxPacketSize 0) and
# works with WinUSB or libusbK on Interface 2. Stock libusb 1.0.30 (and master,
# 2026-12-08) cannot open a composite device whose interfaces use two different
# WinUSB-like drivers: composite_open() calls winusbx_open() once per driver and
# each call opens every interface, so the WinUSB one is opened twice and the
# second open fails ERROR_ACCESS_DENIED. The patch limits each pass to its own
# interfaces (open and close).
#
#   scripts/windows/build-libusb.sh [outdir]      (default: build/libusb)
#   cmake ... -DLIBUSB_STATIC_LIB=<outdir>/lib/libusb-1.0.a
set -euo pipefail

VER=1.0.30
SHA256=fea36f34f9156400209595e300840767ab1a385ede1dc7ee893015aea9c6dbaf
URL="https://github.com/libusb/libusb/releases/download/v${VER}/libusb-${VER}.tar.bz2"

here="$(cd "$(dirname "$0")/../.." && pwd)"
out="$(mkdir -p "${1:-build/libusb}" && cd "${1:-build/libusb}" && pwd)"
work="$out/src"
patch="$here/packaging/windows/libusb-${VER}-composite-subapi.patch"

mkdir -p "$work"
cd "$work"
if [ ! -f "libusb-${VER}.tar.bz2" ]; then
    curl -fsSL -o "libusb-${VER}.tar.bz2" "$URL"
fi
echo "${SHA256}  libusb-${VER}.tar.bz2" | sha256sum -c -
rm -rf "libusb-${VER}"
tar xjf "libusb-${VER}.tar.bz2"
cd "libusb-${VER}"
patch -p1 < "$patch"
./configure --prefix="$out" --disable-shared --enable-static --disable-examples-build \
    --disable-tests-build >/dev/null
make -j"$(nproc)" >/dev/null
make install >/dev/null
echo "patched static libusb: $out/lib/libusb-1.0.a"
