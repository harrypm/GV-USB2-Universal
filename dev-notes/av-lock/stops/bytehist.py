import sys, glob, collections
for path in sys.argv[1:]:
    for f in sorted(glob.glob(path)):
        rows = []
        for l in open(f):
            p = l.split(",")
            if p[0] == "1": rows.append((int(p[1]) * 1e-6, int(p[4]), int(p[6]), int(p[7])))
        rows.sort()
        if len(rows) < 100: continue
        t_end = rows[-1][0]
        mid = [r for r in rows if r[0] > rows[0][0] + 1000 and r[0] < t_end - 1500 and r[2] == 0 and r[3] == 0]
        h = collections.Counter(b for _, b, _, _ in mid)
        short = [(round(t / 1000, 1), b) for t, b, _, _ in mid if b < 1504]
        longs = [(round(t / 1000, 1), b) for t, b, _, _ in mid if b > 1568]
        name = f.replace("\\", "/").split("/")[-1]
        print("%-18s %6d transfers; bytes: %s; under 1504: %d %s; over 1568: %d %s" % (name, len(mid), " ".join("%d:%d" % kv for kv in sorted(h.items()) if kv[1] > len(mid) / 200), len(short), short[:6], len(longs), longs[:4]))