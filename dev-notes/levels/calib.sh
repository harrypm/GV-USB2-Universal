#!/usr/bin/env bash
# GV-USB2 level calibration (2026-12-09): the Intensity Pro 4K plays known
# Rec. 601 test patterns from its analog output into the GV-USB2 (Composite);
# raw frames are captured through the DirectShow driver (uyvy422, the
# device's own codes) and measured per patch by calib.py.
#   patterns: black (Y 16), 50% grey (Y 125), white (Y 235),
#             EBU 75% bars, EBU 100% bars - PAL, then NTSC
# Only processes this script started are stopped (by their Windows PID).
# usage: calib.sh OUTDIR [pal|ntsc|both]
set -u
OUT=${1:?outdir}; WHICH=${2:-both}
FF=/c/Users/$USERNAME/AppData/Local/Programs/vrecord/bin/ffmpeg-ma.exe
mkdir -p "$OUT"
winkill() { local w; w=$(cat "/proc/$1/winpid" 2>/dev/null) || return 0; taskkill //F //PID "$w" >/dev/null 2>&1 || true; }
P=
play() {   # play SYSTEM PATTERN
    if [ -n "$P" ]; then winkill "$P"; wait "$P" 2>/dev/null; P=; fi
    local size rate field src
    if [ "$1" = pal ]; then size=720x576; rate=25; field=tff; else size=720x486; rate=30000/1001; field=bff; fi
    case "$2" in
        black) src="color=c=black:size=$size:rate=$rate" ;;
        grey)  src="color=c=0x7f7f7f:size=$size:rate=$rate" ;;
        white) src="color=c=white:size=$size:rate=$rate" ;;
        bars75)  src="pal75bars=size=$size:rate=$rate" ;;
        bars100) src="pal100bars=size=$size:rate=$rate" ;;
    esac
    "$FF" -nostdin -hide_banner -loglevel error -re -f lavfi -i "$src" -vf "setfield=$field" \
        -c:v v210 -f decklink "Intensity Pro 4K" > "$OUT/play-$1-$2.txt" 2>&1 &
    P=$!
}
systems="pal ntsc"; [ "$WHICH" != both ] && systems=$WHICH
for sys in $systems; do
    for pat in black grey white bars75 bars100; do
        play "$sys" "$pat"
        sleep 2.5
        # 12 frames after a 1 s settle; the device's native raster
        timeout 30 "$FF" -nostdin -hide_banner -loglevel error -f dshow -i "video=GV-USB2" \
            -ss 1 -frames:v 12 -f rawvideo -pix_fmt uyvy422 "$OUT/$sys-$pat.uyvy" 2> "$OUT/cap-$sys-$pat.txt"
        echo "$sys $pat: $(stat -c %s "$OUT/$sys-$pat.uyvy" 2>/dev/null) bytes"
    done
done
if [ -n "$P" ]; then winkill "$P"; wait "$P" 2>/dev/null; fi
