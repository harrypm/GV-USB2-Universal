import sys
# chanflip.py chunks.csv stderr.txt: which channel carries the tone, chunk by chunk, and where that changes
ch = [tuple(int(v) for v in l.split(",")) for l in open(sys.argv[1])]
ch = [c for c in ch if c[0]]
stalls = [(int(p[1]), int(p[2])) for p in (l.split() for l in open(sys.argv[2])) if p and p[0] == "STALL"]
t0 = ch[0][0]
def side(c): return 0 if c[2] > 1500 and c[2] > 3 * c[3] else 1 if c[3] > 1500 and c[3] > 3 * c[2] else -1
prev = None; changes = []
for c in ch:
    s = side(c)
    if s < 0: continue
    if prev is not None and s != prev: changes.append(((c[0] - t0) * 1e-9, prev, s))
    prev = s
print("  tone on channel %d at the start, %d at the end; changes: %d" % (side(ch[5]), prev, len(changes)))
for t, a, b in changes: print("    at %7.2f s: channel %d -> %d" % (t, a, b))
print("  pauses: " + ", ".join("%d ms at %.1f s" % (ms, (t - t0) * 1e-9) for t, ms in stalls))