#!/usr/bin/env python3
"""avtest-stats: the figures of one test capture.

usage: avtest-stats.py RUN_DIR pal|ntsc [TONE_HZ]

Reads from RUN_DIR:
  video.txt   ffmpeg metadata=print of signalstats YAVG per frame (pts in microseconds)
  apkts.csv   ffprobe packet pts,duration of the audio stream
  atb.txt     its time base (e.g. 1/48000)
  beeps.csv   avtest-reduce
  tone.csv    avtest-reduce
Prints the report; writes curve.csv (every 10 s: time, tone-derived audio time error,
nearest flash/beep offset).

Sign: "audio - video" > 0 means the sound comes after the picture.
"""
import bisect
import math
import os
import re
import sys


def linfit(xs, ys):
    n = len(xs)
    if n < 2:
        return (ys[0] if ys else 0.0), 0.0
    mx = sum(xs) / n
    my = sum(ys) / n
    sxx = sum((x - mx) ** 2 for x in xs)
    sxy = sum((x - mx) * (y - my) for x, y in zip(xs, ys))
    b = sxy / sxx if sxx else 0.0
    return my - b * mx, b


def median(v):
    s = sorted(v)
    return s[len(s) // 2]


def main():
    run = sys.argv[1]
    std = sys.argv[2]
    tone_hz = float(sys.argv[3]) if len(sys.argv) > 3 else 997.0
    period = 0.04 if std == "pal" else 1001.0 / 30000.0
    P = lambda name: os.path.join(run, name)

    # ---- video
    frames = []
    cur = None
    with open(P("video.txt"), encoding="utf-8", errors="replace") as f:
        for line in f:
            if line.startswith("frame:"):
                m = re.search(r"pts:\s*(-?\d+)", line)
                cur = int(m.group(1)) if m else None
            elif line.startswith("lavfi.signalstats.YAVG=") and cur is not None:
                frames.append((cur * 1e-6, float(line.split("=")[1])))
                cur = None
    if len(frames) < 10:
        print("ERROR: no video frames in video.txt")
        return 1
    tv = [t for t, _ in frames]
    yv = [y for _, y in frames]
    missing = 0
    odd = 0
    maxdev = 0.0
    gaps = []
    for i in range(1, len(tv)):
        d = tv[i] - tv[i - 1]
        k = round(d / period)
        dev = abs(d - k * period)
        maxdev = max(maxdev, dev)
        if k != 1:
            missing += k - 1
            gaps.append((tv[i - 1], k - 1))
        if dev > 5e-6:
            odd += 1
    vdur = tv[-1] - tv[0] + period
    print(f"video: {len(tv)} frames, first pts {tv[0]:.6f} s, span {vdur:.3f} s, period {period*1000:.4f} ms")
    print(f"  frames missing (pts gaps): {missing} in {len(gaps)} places; steps off the period by > 5 us: {odd}; largest {maxdev*1e6:.1f} us")
    for t, k in gaps[:8]:
        print(f"    gap of {k} frame(s) after {t:.3f} s")

    lo = median(yv)
    hi = max(yv)
    print(f"  luma of the measured box: median {lo:.1f}, max {hi:.1f}")
    flashes = []
    if hi - lo < 30:
        print("  ERROR: no flash seen (is the DeckLink output connected to the stick?)")
    else:
        thr = (lo + hi) / 2
        for i in range(1, len(yv)):
            if yv[i] > thr and yv[i - 1] <= thr:
                flashes.append(i)
        steps = [flashes[i] - flashes[i - 1] for i in range(1, len(flashes))]
        common = median(steps) if steps else 0
        bad = sum(1 for s in steps if s != common)
        print(f"  flashes: {len(flashes)}, every {common} frames ({bad} intervals differ)")
        if flashes:
            i = flashes[min(2, len(flashes) - 1)]
            around = ", ".join(f"{yv[j]:.0f}" for j in range(max(0, i - 1), min(len(yv), i + 3)))
            print(f"  luma around a flash (frame before, flash, 2 after): {around}")

    # ---- audio packets
    tb = 1.0 / 48000.0
    try:
        s = open(P("atb.txt")).read().strip()
        m = re.search(r"(\d+)/(\d+)", s)
        if m:
            tb = int(m.group(1)) / int(m.group(2))
    except OSError:
        pass
    pk = []
    with open(P("apkts.csv")) as f:
        for line in f:
            p = line.strip().split(",")
            if len(p) >= 1 and p[0].lstrip("-").isdigit():
                pk.append(int(p[0]))
    a0 = pk[0] * tb
    # the packets carry no duration in this container: a gap is a step that differs
    # from the usual one (the last packet may be short, it has no successor)
    pstep = median([pk[i + 1] - pk[i] for i in range(len(pk) - 1)])
    agaps = [(pk[i] * tb, (pk[i + 1] - pk[i] - pstep) * tb) for i in range(len(pk) - 2)
             if pk[i + 1] - pk[i] != pstep]
    asamples = 0
    with open(P("beeps.csv")) as f:
        m = re.search(r"frames (\d+)", f.readline())
        if m:
            asamples = int(m.group(1))
    adur = asamples / 48000.0
    tail = (pk[-1] - pk[0]) * tb * 48000.0
    print(f"audio: {len(pk)} packets of {pstep * tb * 48000.0:.0f} samples, first pts {a0:.6f} s, "
          f"{asamples} samples decoded = {adur:.3f} s (last packet starts at sample {tail:.0f})")
    print(f"  timestamp gaps between packets: {len(agaps)}")
    for t, g in agaps[:8]:
        print(f"    {g*1000:+.3f} ms after {t:.3f} s")
    print(f"  audio start - video start: {(a0 - tv[0])*1000:+.2f} ms")

    # ---- beeps against flashes
    beeps = []
    with open(P("beeps.csv")) as f:
        for line in f:
            if line.startswith("#"):
                print("  " + line[2:].strip())
                continue
            p = line.strip().split(",")
            if len(p) >= 4:
                beeps.append((int(p[1]), float(p[2]), float(p[3])))
    bt = [a0 + c / 48000.0 - 0.020 for _, c, _ in beeps]   # centre of a 40 ms beep -> its start
    bo = [a0 + o / 48000.0 for o, _, _ in beeps]
    if beeps:
        st = [beeps[i][0] - beeps[i - 1][0] for i in range(1, len(beeps))]
        if st:
            print(f"  beeps: {len(beeps)}, interval {sum(st)/len(st):.3f} samples mean (min {min(st)}, max {max(st)}); "
                  f"peak {median([b[2] for b in beeps]):.0f}")
        dd = [(bt[i] - bo[i]) * 1000 for i in range(len(bt))]
        print(f"  beep start by centroid minus by threshold: {sum(dd)/len(dd):+.3f} ms mean, spread {max(dd)-min(dd):.3f} ms")
    else:
        print("  ERROR: no beeps found")

    pairs = []
    for i in flashes:
        tf = tv[i]
        j = bisect.bisect_left(bt, tf)
        best = None
        for c in (j - 1, j):
            if 0 <= c < len(bt) and (best is None or abs(bt[c] - tf) < abs(bt[best] - tf)):
                best = c
        if best is not None and abs(bt[best] - tf) < 0.5:
            pairs.append((tf, (bt[best] - tf) * 1000.0))
    slope_ev = None
    if len(pairs) >= 4:
        xs = [p[0] for p in pairs]
        ys = [p[1] for p in pairs]
        a, b = linfit(xs, ys)
        slope_ev = b
        n3 = min(3, len(ys))
        print(f"audio - video at the flashes ({len(pairs)} events):")
        print(f"  first {sum(ys[:n3])/n3:+.3f} ms, last {sum(ys[-n3:])/n3:+.3f} ms, min {min(ys):+.3f}, max {max(ys):+.3f}")
        print(f"  fitted drift {b*3600:+.2f} ms/hour = {b*1000:+.2f} ppm")
        late = [y for x, y in pairs if x - xs[0] >= 60.0]
        if len(late) >= 4:
            print(f"  after the first 60 s: mean {sum(late)/len(late):+.3f} ms, min {min(late):+.3f}, max {max(late):+.3f}, "
                  f"peak to peak {max(late)-min(late):.3f} ms")
    else:
        print(f"audio - video: only {len(pairs)} flash/beep pairs, no figure")

    # ---- tone
    tone = []
    with open(P("tone.csv")) as f:
        for line in f:
            if line.startswith("#"):
                continue
            p = line.strip().split(",")
            if len(p) >= 6:
                tone.append((a0 + int(p[1]) / 48000.0, float(p[2]), float(p[3]), float(p[4]), float(p[5])))
    tone = tone[1:-1]   # edges
    curve = []
    if len(tone) > 20:
        amps = [t[1] for t in tone]
        amed = median(amps)
        tt = [t[0] for t in tone]
        # audio time error: a tone that reads fast = fewer samples per source second
        # = the sound early in the file = audio - video going negative
        err = [-(t[2] - tone[0][2]) / (2 * math.pi * tone_hz) * 1000.0 for t in tone]
        a, b = linfit(tt, err)
        print(f"tone ({tone_hz:g} Hz, right channel, {len(tone)} blocks of 0.1 s):")
        print(f"  amplitude median {amed:.0f} (min {min(amps):.0f}, max {max(amps):.0f}) of 32768")
        print(f"  audio clock against the source: {b*1000:+.3f} ppm over the capture "
              f"({b*3600:+.2f} ms/hour), end - start {err[-1]-err[0]:+.3f} ms")
        late = [(x, y) for x, y in zip(tt, err) if x - tt[0] >= 60.0]
        if len(late) > 20:
            ly = [y for _, y in late]
            a2, b2 = linfit([x for x, _ in late], ly)
            res = [y - (a2 + b2 * x) for x, y in late]
            rms = math.sqrt(sum(r * r for r in res) / len(res))
            print(f"  after the first 60 s: {b2*1000:+.3f} ppm, peak to peak {max(ly)-min(ly):.4f} ms, "
                  f"rms about the line {rms*1000:.1f} us")
        steps = [abs(err[i] - err[i - 1]) for i in range(1, len(err))]
        imax = max(range(len(steps)), key=lambda i: steps[i])
        print(f"  largest step between blocks: {steps[imax]*1000:.1f} us at {tt[imax+1]:.1f} s (one sample = 20.8 us)")
        snr = [20 * math.log10((t[1] / math.sqrt(2)) / t[3]) if t[3] > 0 and t[1] > 0 else 0.0 for t in tone]
        smed = median(snr)
        worst = sorted(range(len(snr)), key=lambda i: snr[i])[:5]
        low = sum(1 for s in snr if s < smed - 6.0)
        print(f"  tone against everything else, per block: median {smed:.1f} dB, worst {min(snr):.1f} dB; "
              f"{low} blocks more than 6 dB under the median")
        print("  worst blocks: " + ", ".join(f"{snr[i]:.1f} dB at {tt[i]:.1f} s" for i in sorted(worst)))
        drop = sum(1 for x in amps if x < 0.8 * amed or x > 1.2 * amed)
        print(f"  blocks with the amplitude off by > 20 %: {drop}")

        print("  time (s)   audio time error by the tone (ms)   audio - video at the nearest flash (ms)")
        marks = [2, 5, 10, 20, 30, 45, 60, 120, 300, 600, 900, 1200, 1800, 2400, 3000, 3600]
        t0 = tt[0]
        px = [p[0] for p in pairs]
        for mk in marks + [tt[-1] - t0]:
            if mk > tt[-1] - t0 + 1e-9:
                continue
            i = min(range(len(tt)), key=lambda i: abs(tt[i] - t0 - mk)) if mk < 100 else \
                min(len(tt) - 1, max(0, bisect.bisect_left(tt, t0 + mk)))
            ev = ""
            if px:
                j = min(len(px) - 1, max(0, bisect.bisect_left(px, tt[i])))
                if j > 0 and abs(px[j - 1] - tt[i]) < abs(px[j] - tt[i]):
                    j -= 1
                ev = f"{pairs[j][1]:+.3f}"
            print(f"  {mk:8.0f}   {err[i]:+10.4f}                          {ev}")
        nxt = t0
        for x, y in zip(tt, err):
            if x >= nxt:
                ev = ""
                if px:
                    j = min(len(px) - 1, max(0, bisect.bisect_left(px, x)))
                    ev = f"{pairs[j][1]:.4f}"
                curve.append(f"{x - t0:.1f},{y:.5f},{ev}")
                nxt += 10.0
        if slope_ev is not None:
            print(f"  cross-check: drift by flash/beep {slope_ev*1000:+.2f} ppm, by the tone {b*1000:+.2f} ppm")
    else:
        print("tone: too few blocks")
    with open(P("curve.csv"), "w") as f:
        f.write("t_s,tone_audio_time_error_ms,audio_minus_video_ms\n")
        f.write("\n".join(curve) + "\n")
    print(f"audio span - video span: {(adur - vdur)*1000:+.2f} ms")
    return 0


if __name__ == "__main__":
    sys.exit(main())
