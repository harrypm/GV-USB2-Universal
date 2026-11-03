#!/usr/bin/env python3
"""SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause

Numeric sanity analysis for raw packed-4:2:2 captures (headerless).

Raw dumps have no headers, so geometry must be passed explicitly. The
script reports per-frame luma/chroma statistics and AUTO-DETECTS the
wire byte order: in YUYV, luma samples sit at even byte offsets; in
UYVY, at odd offsets. Luma has far higher variance than chroma in any
real picture, so comparing the standard deviation of even vs odd byte
positions settles it from hard data.

Usage:
  python3 scripts/yuv_stats.py FILE -H 576            # PAL 720x576
  python3 scripts/yuv_stats.py FILE -H 480            # NTSC 720x480
  python3 scripts/yuv_stats.py FILE -H 576 -n 25 --skip 5
"""
import argparse
import statistics
import sys

p = argparse.ArgumentParser(description=__doc__)
p.add_argument("file", help="raw capture file")
p.add_argument("-w", type=int, default=720, help="width (default 720)")
p.add_argument("-H", "--height", type=int, required=True,
               help="height (480 NTSC / 576 PAL)")
p.add_argument("-n", "--frames", type=int, default=10,
               help="frames to analyse (default 10)")
p.add_argument("--skip", type=int, default=0,
               help="frames to skip first (default 0)")
a = p.parse_args()

FSZ = a.w * a.height * 2

try:
    with open(a.file, "rb") as f:
        f.seek(a.skip * FSZ)
        data = f.read(a.frames * FSZ)
except OSError as e:
    sys.exit(f"cannot read {a.file}: {e}")

import os
total = os.path.getsize(a.file)
n_total = total // FSZ
frames = len(data) // FSZ
if frames == 0:
    sys.exit("no complete frames in the analysed range")
print(f"file: {a.file}")
print(f"  size {total} bytes = {n_total} complete frames "
      f"({FSZ} B each) + {total % FSZ} B remainder")
print(f"  analysing {frames} frame(s) starting at #{a.skip}")

even_all, odd_all = [], []
for i in range(frames):
    fr = data[i * FSZ:(i + 1) * FSZ]
    even = fr[0::2]   # Y samples if YUYV, U/V samples if UYVY
    odd = fr[1::2]    # the opposite
    even_all.extend(even)
    odd_all.extend(odd)

    if a.frames <= 32:
        # byte-offset interpretation for a quick look at both readings
        y_yuyv = fr[0::2]        # YUYV reading: luma at even offsets
        u_yuyv = fr[1::4]
        v_yuyv = fr[3::4]
        print(f"  frame {i}: "
              f"YUYV-reading Y mean={statistics.fmean(y_yuyv):6.1f} "
              f"std={statistics.pstdev(y_yuyv):6.1f} "
              f"U={statistics.fmean(u_yuyv):6.1f} "
              f"V={statistics.fmean(v_yuyv):6.1f} | "
              f"UYVY-reading Y mean={statistics.fmean(odd):6.1f} "
              f"std={statistics.pstdev(odd):6.1f}")

sd_even = statistics.pstdev(even_all)
sd_odd = statistics.pstdev(odd_all)
mean_even = statistics.fmean(even_all)
mean_odd = statistics.fmean(odd_all)
print()
print(f"  even-offset bytes: mean={mean_even:.1f} std={sd_even:.1f}")
print(f"  odd-offset  bytes: mean={mean_odd:.1f} std={sd_odd:.1f}")

# luma variance is much higher than chroma variance in real pictures
if sd_even > 2 * sd_odd:
    verdict = ("YUYV (luma at even byte offsets) — matches the Windows "
               "driver's YUY2 label")
elif sd_odd > 2 * sd_even:
    verdict = ("UYVY (luma at odd byte offsets) — matches the Linux "
               "kernel driver's UYVY label")
else:
    verdict = ("INCONCLUSIVE (variance too similar — black/blue screen "
               "or static?)")
print(f"  byte-order verdict: {verdict}")
