import sys, struct, wave
for p in sys.argv[1:]:
    w = wave.open(p); n = w.getnframes(); s = struct.unpack("<%dh" % (2 * n), w.readframes(n)); a = s[0::2]; b = s[1::2]
    k = (n // 48000) * 48000   # whole seconds: the tone and the beeps average out
    print("%-12s ch0: dc %+6.2f peak %5d | ch1: dc %+6.2f peak %5d" % (p.replace("\\", "/").split("/")[-1], sum(a[:k]) / k, max(abs(v) for v in a), sum(b[:k]) / k, max(abs(v) for v in b)))