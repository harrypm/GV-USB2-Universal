#!/usr/bin/env bash
# GV-USB2 level calibration with libgvusb2 directly (gvusb2-capture), so
# decoder settings can be tried: the Intensity Pro 4K plays known Rec. 601
# patterns from its analog output into the GV-USB2 (Composite) and raw
# frames are captured for calib.py.
# Only processes this script started are stopped (by their Windows PID).
# usage: calib-tool.sh OUTDIR pal|ntsc [gvusb2-capture options...]
#   e.g. calib-tool.sh out ntsc --tw 0x0c=0xdc --contrast 101
set -u
OUT=${1:?outdir}; SYS=${2:?pal|ntsc}; shift 2
FF=/c/Users/$USERNAME/AppData/Local/Programs/vrecord/bin/ffmpeg-ma.exe
TOOL=/c/Users/$USERNAME/AppData/Local/Temp/claude/s/763847598437/scratchpad/build-win/gvusb2-capture.exe
mkdir -p "$OUT"
winkill() { local w; w=$(cat "/proc/$1/winpid" 2>/dev/null) || return 0; taskkill //F //PID "$w" >/dev/null 2>&1 || true; }
if [ "$SYS" = pal ]; then size=720x576; rate=25; field=tff; else size=720x486; rate=30000/1001; field=bff; fi
for pat in black grey white bars75 bars100; do
    case "$pat" in
        black) src="color=c=black:size=$size:rate=$rate" ;;
        grey)  src="color=c=0x7f7f7f:size=$size:rate=$rate" ;;
        white) src="color=c=white:size=$size:rate=$rate" ;;
        bars75)  src="pal75bars=size=$size:rate=$rate" ;;
        bars100) src="pal100bars=size=$size:rate=$rate" ;;
    esac
    "$FF" -nostdin -hide_banner -loglevel error -re -f lavfi -i "$src" -vf "setfield=$field" \
        -c:v v210 -f decklink "Intensity Pro 4K" > /dev/null 2>&1 &
    P=$!
    sleep 2.5
    timeout 30 "$TOOL" -s "$SYS" -n 40 --stats-interval 0 -o "$OUT/$SYS-$pat.uyvy" "$@" 2> "$OUT/tool-$SYS-$pat.txt"
    winkill "$P"; wait "$P" 2>/dev/null
done
grep -h "TW9910 0x" "$OUT"/tool-"$SYS"-black.txt
