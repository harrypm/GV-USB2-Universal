#!/usr/bin/env python3
"""SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause

ASCII rendering of the luma plane of one raw YUYV frame — lets you
"see" a headerless capture in a terminal without a player, plus
row/column mean statistics to characterise patterns (bars, noise,
flat screens).

Usage:
  python3 scripts/luma_ascii.py FILE -H 576                # PAL frame 0
  python3 scripts/luma_ascii.py FILE -H 576 -f 10 --cols 90
"""
import argparse
import sys

p = argparse.ArgumentParser(description=__doc__)
p.add_argument("file", help="raw YUYV capture")
p.add_argument("-w", type=int, default=720, help="width (default 720)")
p.add_argument("-H", "--height", dest="height", type=int, required=True,
               help="height (480 NTSC / 576 PAL)")
p.add_argument("-f", "--frame", type=int, default=0, help="frame index")
p.add_argument("--cols", type=int, default=80, help="ascii output width")
a = p.parse_args()

FSZ = a.w * a.height * 2
with open(a.file, "rb") as fh:
    fh.seek(a.frame * FSZ)
    fr = fh.read(FSZ)
if len(fr) < FSZ:
    sys.exit(f"short read: frame {a.frame} beyond end of file")

# YUYV: luma at even byte offsets (verified on hardware 2026-11-03)
y = fr[0::2]

rows, cols = a.height, a.w
row_means = [sum(y[r * cols:(r + 1) * cols]) / cols for r in range(rows)]
col_means = [sum(y[c::cols]) / rows for c in range(cols)]

print(f"frame {a.frame}: Y mean={sum(y) / len(y):.1f} "
      f"min={min(y)} max={max(y)}")
print(f"row means: min={min(row_means):.1f} max={max(row_means):.1f}")
print(f"col means: min={min(col_means):.1f} max={max(col_means):.1f}")
print(f"luma ascii ({a.cols} cols, dark->light = ' .:-=+*#%@'):")
print()

out_cols = a.cols
out_rows = max(1, round(rows / cols * out_cols * 0.5))
ramp = " .:-=+*#%@"
for orow in range(out_rows):
    r0 = orow * rows // out_rows
    r1 = max(r0 + 1, (orow + 1) * rows // out_rows)
    line = []
    for ocol in range(out_cols):
        c0 = ocol * cols // out_cols
        c1 = max(c0 + 1, (ocol + 1) * cols // out_cols)
        tot = cnt = 0
        for r in range(r0, r1):
            row = y[r * cols:(r + 1) * cols]
            tot += sum(row[c0:c1])
            cnt += (c1 - c0)
        v = tot / cnt
        line.append(ramp[min(9, int(v * 10 // 256))])
    print("".join(line))
