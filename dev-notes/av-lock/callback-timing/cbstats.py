import sys
rows = []
for l in open(sys.argv[1]):
    p = l.split(",")
    rows.append((int(p[0]), int(p[1]) * 1e-6, int(p[2]) * 1e-6, int(p[3]) * 1e-6, int(p[4]), int(p[5]), int(p[6]), int(p[7])))
rows.sort(key=lambda r: r[1])
skip = 3000.0   # ms: the start-up
R = [r for r in rows if r[1] > skip]
aud = [r for r in R if r[0] == 1]; vid = [r for r in R if r[0] == 0]
def pct(v, q): s = sorted(v); return s[min(len(s) - 1, int(q * len(s)))]
def show(name, v):
    print("  %-34s n %6d  median %7.3f  99 %% %7.3f  99.9 %% %7.3f  max %8.3f ms" % (name, len(v), pct(v, .5), pct(v, .99), pct(v, .999), max(v)))
print("after the first 3 s: %d audio and %d video callbacks over %.1f s" % (len(aud), len(vid), (R[-1][1] - R[0][1]) / 1000))
show("audio cb to audio cb", [aud[i][1] - aud[i - 1][1] for i in range(1, len(aud))])
show("video cb to video cb", [vid[i][1] - vid[i - 1][1] for i in range(1, len(vid))])
show("audio cb: packets + ring", [r[2] for r in aud]); show("audio cb: whole (with resubmit)", [r[3] for r in aud])
show("video cb: packets + frames", [r[2] for r in vid]); show("video cb: whole (with resubmit)", [r[3] for r in vid])
idle = [R[i][1] - (R[i - 1][1] + R[i - 1][3]) for i in range(1, len(R))]
show("no callback running (thread in libusb)", idle)
big = [(R[i][1], idle[i - 1]) for i in range(1, len(R)) if idle[i - 1] > 20.0]
print("  gaps > 20 ms with no callback running: %d; times (s): %s" % (len(big), " ".join("%.1f(%.0f)" % (t / 1000, g) for t, g in big[:14])))
slow = [(r[1], r[3], r[0]) for r in R if r[3] > 10.0]
print("  callbacks longer than 10 ms: %d; %s" % (len(slow), " ".join("%s@%.1f(%.0f)" % ("AV"[1 - k], t / 1000, d) for t, d, k in slow[:14])))
print("  audio: zero-length packets %d, bad packets %d, transfers not completed %d" % (sum(r[5] for r in aud), sum(r[6] for r in aud), sum(1 for r in aud if r[7] != 0)))
by = [r[4] for r in aud]
print("  audio bytes per transfer: min %d median %d max %d; under 1400: %d" % (min(by), pct(by, .5), max(by), sum(1 for b in by if b < 1400)))
# byte deficit against time: lowest in each second (just after a catch-up), where it steps
t0 = aud[0][1]; tot = 0; defs = []
for r in aud:
    tot += r[4]; defs.append((r[1], ((r[1] - t0) / 1000 * 47998.91 * 4 - tot) / 192.0))   # ms of audio
sec = {}
for t, dv in defs: k = int(t / 1000); sec[k] = min(sec.get(k, 1e9), dv)
ks = sorted(sec); steps = [(k, sec[k] - sec[ks[i - 1]]) for i, k in enumerate(ks) if i and sec[k] - sec[ks[i - 1]] > 3.0]
print("  audio missing against time: %.1f ms at the end (lowest in the last second); steps > 3 ms in a second: %d: %s" % (sec[ks[-1]] - sec[ks[0]], len(steps), " ".join("%ds:+%.0f" % (k, s) for k, s in steps[:20])))