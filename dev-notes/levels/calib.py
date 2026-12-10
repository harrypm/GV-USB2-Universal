"""GV-USB2 level calibration: measure captured uyvy422 frames per patch.

usage: python calib.py OUTDIR
Reads OUTDIR/<system>-<pattern>.uyvy (calib.sh) and prints the mean Y / Cb /
Cr of each patch against Rec. 601 (8-bit studio codes), plus the luma gain and
offset of the capture (fit on black / grey / white) and the chroma gain on the
bars.
"""
import os
import sys

W = 720
EXPECT_FLAT = {"black": 16.0, "grey": 16.0 + 219.0 * 127.0 / 255.0, "white": 235.0}
# ffmpeg's pal75bars / pal100bars: EBU, 8 bars; white is 100% in both (EBU 100/0/75/0)
BARS = [(1, 1, 1), (1, 1, 0), (0, 1, 1), (0, 1, 0), (1, 0, 1), (1, 0, 0), (0, 0, 1), (0, 0, 0)]
NAMES = ["white", "yellow", "cyan", "green", "magenta", "red", "blue", "black"]
LINES = {"pal": 576, "ntsc": 480}


def rec601(r, g, b):
    y = 0.299 * r + 0.587 * g + 0.114 * b
    return 16 + 219 * y, 128 + 224 * (b - y) / 1.772, 128 + 224 * (r - y) / 1.402


def frames(path, h):
    data = open(path, "rb").read()
    if len(data) % (W * h * 2):
        raise SystemExit("%s: %d bytes is no whole number of 720x%d frames" % (path, len(data), h))
    n = len(data) // (W * h * 2)
    # the last 12 frames only: the first ones can still be settling
    keep = min(n, 12)
    return data[(n - keep) * W * h * 2:], h, keep


def region_mean(data, h, n, x0, x1, y0, y1):
    """Mean Y, Cb, Cr over x0..x1 (even), y0..y1, every frame."""
    sy = sc = sr = 0.0
    cy = cc = 0
    frame = W * h * 2
    for f in range(n):
        base = f * frame
        for y in range(y0, y1):
            row = base + y * W * 2
            for x in range(x0 & ~1, x1 & ~1, 2):
                o = row + x * 2
                u, y0v, v, y1v = data[o], data[o + 1], data[o + 2], data[o + 3]
                sy += y0v + y1v
                cy += 2
                sc += u
                sr += v
                cc += 1
    return sy / cy, sc / cc, sr / cc


def main():
    out = sys.argv[1]
    for system in ("pal", "ntsc"):
        flat = {}
        for pat in ("black", "grey", "white"):
            p = os.path.join(out, "%s-%s.uyvy" % (system, pat))
            if not os.path.exists(p):
                continue
            data, h, n = frames(p, LINES[system])
            flat[pat] = region_mean(data, h, n, 120, 600, h // 5, h * 4 // 5)
        if not flat:
            continue
        print("== %s (%d lines)" % (system.upper(), h))
        for pat, (y, cb, cr) in flat.items():
            print("  %-6s Y %6.2f (Rec.601 %6.2f)  Cb %6.2f  Cr %6.2f" % (pat, y, EXPECT_FLAT[pat], cb, cr))
        if "black" in flat and "white" in flat:
            gain = (flat["white"][0] - flat["black"][0]) / 219.0
            print("  luma: black %.2f white %.2f -> gain %.4f, black offset %+.2f codes" % (
                flat["black"][0], flat["white"][0], gain, flat["black"][0] - 16.0))
        for pat, pct in (("bars75", 0.75), ("bars100", 1.0)):
            p = os.path.join(out, "%s-%s.uyvy" % (system, pat))
            if not os.path.exists(p):
                continue
            data, h, n = frames(p, LINES[system])
            bw = W / 8.0
            print("  %s:" % pat)
            cgain = []
            for i, (r, g, b) in enumerate(BARS):
                x0 = int(i * bw + bw * 0.3)
                x1 = int(i * bw + bw * 0.7)
                y, cb, cr = region_mean(data, h, n, x0, x1, h * 3 // 10, h * 7 // 10)
                level = 1.0 if i == 0 else pct
                ey, ecb, ecr = rec601(r * level, g * level, b * level)
                mag = ((cb - 128) ** 2 + (cr - 128) ** 2) ** 0.5
                emag = ((ecb - 128) ** 2 + (ecr - 128) ** 2) ** 0.5
                if emag > 1:
                    cgain.append(mag / emag)
                print("    %-8s Y %6.1f (%6.1f)  Cb %6.1f (%6.1f)  Cr %6.1f (%6.1f)" % (NAMES[i], y, ey, cb, ecb, cr, ecr))
            if cgain:
                print("    chroma gain (bars): %.4f" % (sum(cgain) / len(cgain)))


main()
