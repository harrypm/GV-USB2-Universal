#!/usr/bin/env python3
"""stamp-stats: jitter of libgvusb2's bus time stamps against a straight line.

usage: stamp-stats.py frames.csv chunks.csv pal|ntsc

For frames (seq) and audio chunks (sample position): fits time = a + b x count over the
capture after the first 2 s and reports how far the stamps scatter about it, once for
the bus stamps (t_ns) and once for the time the callback ran. The two slopes give the
audio clock against the video clock without looking at the signal.
"""
import math
import sys


def linfit(xs, ys):
    n = len(xs)
    mx = sum(xs) / n
    my = sum(ys) / n
    sxx = sum((x - mx) ** 2 for x in xs)
    sxy = sum((x - mx) * (y - my) for x, y in zip(xs, ys))
    b = sxy / sxx
    return my - b * mx, b


def load(path):
    rows = []
    for line in open(path):
        p = line.strip().split(",")
        if len(p) == 3 and int(p[1]) >= 0:
            rows.append((int(p[0]), int(p[1]) * 1e-9, int(p[2]) * 1e-9))
    return rows


def spread(name, xs, ts, unit_s):
    a, b = linfit(xs, ts)
    res = sorted((t - (a + b * x)) * 1e6 for x, t in zip(xs, ts))
    n = len(res)
    rms = math.sqrt(sum(r * r for r in res) / n)
    pct = lambda q: res[min(n - 1, int(q * n))]
    print(f"  {name}: rms {rms:8.1f} us, 1 % .. 99 % {pct(0.01):+9.1f} .. {pct(0.99):+9.1f} us, "
          f"min {res[0]:+10.1f}, max {res[-1]:+10.1f} us; {sum(1 for r in res if abs(r) > 10000)} beyond 10 ms")
    return a, b


def main():
    fr = load(sys.argv[1])
    ch = load(sys.argv[2])
    std = sys.argv[3]
    period = 0.04 if std == "pal" else 1001.0 / 30000.0
    fr = [r for r in fr if r[1] > 2.0]
    ch = [r for r in ch if r[1] > 2.0]
    span = fr[-1][1] - fr[0][1]
    gaps = sum(1 for i in range(1, len(fr)) if fr[i][0] != fr[i - 1][0] + 1)
    print(f"frames: {len(fr)} over {span:.1f} s, seq gaps {gaps}")
    _, bv = spread("bus stamps     ", [r[0] for r in fr], [r[1] for r in fr], period)
    spread("callback times ", [r[0] for r in fr], [r[2] for r in fr], period)
    lat = sorted((r[2] - r[1]) * 1e3 for r in fr)
    print(f"  callback after the stamp: median {lat[len(lat)//2]:.2f} ms, max {lat[-1]:.2f} ms")
    print(f"chunks: {len(ch)}")
    _, ba = spread("bus stamps     ", [r[0] for r in ch], [r[1] for r in ch], 1 / 48000.0)
    spread("callback times ", [r[0] for r in ch], [r[2] for r in ch], 1 / 48000.0)
    lat = sorted((r[2] - r[1]) * 1e3 for r in ch)
    print(f"  callback after the stamp: median {lat[len(lat)//2]:.2f} ms, max {lat[-1]:.2f} ms")
    # one frame takes bv s of host time, one sample ba s
    frame_ppm = (bv / period - 1) * 1e6
    samp_ppm = (ba * 48000.0 - 1) * 1e6
    print(f"host seconds per nominal second: video {frame_ppm:+.2f} ppm, audio {samp_ppm:+.2f} ppm")
    print(f"audio clock against the video clock: {frame_ppm - samp_ppm:+.2f} ppm "
          f"(samples per frame {bv / ba:.4f}, nominal {period * 48000.0:.4f})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
