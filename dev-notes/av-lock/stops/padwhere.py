import sys
ch = [tuple(int(v) for v in l.split(",")) for l in open(sys.argv[1])]; ch = [c for c in ch if c[0]]
ev = [l.split() for l in open(sys.argv[2]) if l[:3] in ("PAD", "HOL", "ROU")]
t0 = ch[0][0]
print("  first chunk's bus time = 0; chunks %d over %.2f s" % (len(ch), (ch[-1][0] - t0) * 1e-9))
for e in ev:
    rel = (int(e[1]) - t0) * 1e-6
    if e[0] == "PAD": print("    %8.1f ms  PAD %s bytes (transfer brought %s)" % (rel, e[2], e[3]))
    elif e[0] == "HOLE": print("    %8.1f ms  HOLE %s frames" % (rel, e[2]))
    else: print("    %8.1f ms  first round ends" % rel)