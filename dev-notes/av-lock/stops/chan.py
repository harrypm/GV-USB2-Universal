import sys, struct, wave
for p in sys.argv[1:]:
    w = wave.open(p); n = w.getnframes(); s = struct.unpack("<%dh" % (2 * n), w.readframes(n)); L = s[0::2]; R = s[1::2]
    def mean(v): return sum(abs(x) for x in v) / max(1, len(v))
    print("%-14s %.2f s | ch0 (left): peak %5d mean %6.1f | ch1 (right): peak %5d mean %6.1f | first second ch0 %6.1f ch1 %6.1f" % (p.replace("\\", "/").split("/")[-1], n / 48000, max(abs(x) for x in L), mean(L), max(abs(x) for x in R), mean(R), mean(L[:48000]), mean(R[:48000])))