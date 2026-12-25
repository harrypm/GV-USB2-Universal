#!/usr/bin/env bash
# First frames of the first capture after the source changed standard
# (the session opens in the last standard, detects the other, switches the
# decoder and starts). usage: first-frame-test.sh LABEL
set -u
LABEL=${1:?label}
AB=/c/Users/$USERNAME/AppData/Local/Temp/claude/s/763847598437/scratchpad/ab
OUT=$AB/$LABEL; mkdir -p "$OUT"; cd "$OUT" || exit 1
FF=/c/Users/$USERNAME/AppData/Local/Programs/vrecord/bin/ffmpeg-ma.exe
winkill() { local w; w=$(cat "/proc/$1/winpid" 2>/dev/null) || return 0; taskkill //F //PID "$w" >/dev/null 2>&1 || true; }
P=
play() {
    if [ -n "$P" ]; then winkill "$P"; wait "$P" 2>/dev/null; fi
    if [ "$1" = pal ]; then src="smptebars=size=720x576:rate=25"; f=tff; else src="smptebars=size=720x486:rate=30000/1001"; f=bff; fi
    "$FF" -nostdin -hide_banner -loglevel error -re -f lavfi -i "$src" -vf "setfield=$f" -c:v v210 -f decklink "Intensity Pro 4K" >/dev/null 2>&1 &
    P=$!
}
grab() {   # grab NAME FRAMES
    "$FF" -nostdin -hide_banner -loglevel error -f dshow -i "video=GV-USB2" -frames:v "$2" \
        -vf "signalstats,metadata=mode=print:file=$1.txt" -f null - 2>/dev/null
    sat=$(grep -o "SATAVG=[0-9.]*" "$1.txt" | cut -d= -f2 | awk '{printf "%.1f ", $1}')
    y=$(grep -o "YAVG=[0-9.]*" "$1.txt" | cut -d= -f2 | awk '{printf "%.1f ", $1}')
    echo "$1: SAT $(echo $sat | cut -d' ' -f1-5) | Y $(echo $y | cut -d' ' -f1-5)"
}
for round in 1 2; do
    play pal;  sleep 3; grab "r$round-pal-prime" 5
    play ntsc; sleep 3; grab "r$round-ntsc-first" 30; grab "r$round-ntsc-again" 30
    play pal;  sleep 3; grab "r$round-pal-first" 30;  grab "r$round-pal-again" 30
done
winkill "$P"; wait "$P" 2>/dev/null
