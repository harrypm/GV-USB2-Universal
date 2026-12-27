import sys
# stall.py CSV: what each injected pause of the event thread cost in audio
rows = []
for l in open(sys.argv[1]):
    p = l.split(",")
    rows.append((int(p[0]), int(p[1]) * 1e-6, int(p[4])))
rows.sort(key=lambda r: r[1])
aud = [(t, b) for k, t, b in rows if k == 1]; stalls = [(t, b) for k, t, b in rows if k == 2]
t0 = aud[0][0]; tot = 0; d = []
for t, b in aud:
    tot += b; d.append((t, (t - t0) / 1000 * 47998.91 / 48.0 - tot / 192.0))      # ms of audio missing against time
def low(a, b):
    v = [x for t, x in d if a <= t < b]; return min(v) if v else float("nan")
print("  pause ms   at s | audio missing before / after (ms)   lost | audio callbacks after the pause: ms between them")
for t, ms in stalls:
    before = low(t - 3000, t - 50); after = low(t + ms + 600, t + ms + 3000)
    nxt = [x for x, b in aud if x > t]
    iv = ["%.0f" % (nxt[i] - nxt[i - 1]) for i in range(1, min(len(nxt), 14))]
    print("  %8d %6.1f | %8.2f %8.2f                  %+6.1f | %s" % (ms, t / 1000, before, after, after - before, " ".join(iv)))