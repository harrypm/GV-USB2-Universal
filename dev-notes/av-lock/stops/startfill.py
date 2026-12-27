import sys
for path in sys.argv[1:]:
    rows = []
    for l in open(path):
        p = l.split(",")
        if int(p[0]) == 1: rows.append((int(p[1]) * 1e-6, int(p[4]), int(p[5]), int(p[6]), int(p[7])))
    rows.sort()
    t0 = rows[0][0]; tot = 0
    print(path.replace("\\", "/").split("/")[-1], "first audio callback at %.1f ms after the program's t0" % t0)
    print("   transfer  time ms  bytes zero bad | audio received (ms) - time since first transfer's start (ms)")
    marks = [0.05, 0.1, 0.2, 0.3, 0.5, 0.75, 1.0, 1.5, 2.0, 3.0, 5.0, 10.0, 30.0, 60.0, 100.0]; mi = 0
    for i, (t, b, z, bad, st) in enumerate(rows):
        tot += b
        el = t - t0 + 8.0          # the first transfer covers the 8 ms before its completion
        d = tot / 192.0 - el
        if i < 14: print("   %8d %8.1f %6d %4d %3d | %+7.2f" % (i, t - t0, b, z, bad, d))
        elif mi < len(marks) and (t - t0) / 1000 >= marks[mi]:
            print("   %8d %8.1f %6d %4d %3d | %+7.2f   (at %.2f s)" % (i, t - t0, b, z, bad, d, marks[mi])); mi += 1