import sys
# holestats.py chunks.csv stderr.txt [rate]: the sample count against bus time around each injected pause
rate = float(sys.argv[3]) if len(sys.argv) > 3 else 47998.91
ch = [(int(p[0]), int(p[1])) for p in (l.split(",") for l in open(sys.argv[1])) if int(p[0])]
stalls = [(int(p[1]), int(p[2])) for p in (l.split() for l in open(sys.argv[2])) if p and p[0] == "STALL"]
t0, e0 = ch[0]
d = [((t - t0) * 1e-6, (e - e0) / rate * 1000.0 - (t - t0) * 1e-6) for t, e in ch]     # ms: audio time - bus time
def hi(a, b):
    v = [x for t, x in d if a <= t < b]; return max(v) if v else float("nan")
print("  chunks %d over %.1f s; audio time - bus time: start %+.2f ms, end %+.2f ms (highest in the first and the last 2 s)" % (len(d), d[-1][0] / 1000, hi(0, 2000), hi(d[-1][0] - 2000, d[-1][0] + 1)))
print("  pause ms   at s | audio - bus time before / lowest within 1 s / after (ms) | step")
for t, ms in stalls:
    s = (t - t0) * 1e-6
    before = hi(s - 3000, s - 50); after = hi(s + ms + 1500, s + ms + 4000)
    low = min([x for tt, x in d if s <= tt < s + ms + 1000] or [float("nan")])
    print("  %8d %6.1f | %+9.2f %+10.2f %+9.2f                              | %+6.2f" % (ms, s / 1000, before, low, after, after - before))