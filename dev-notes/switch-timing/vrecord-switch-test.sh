#!/usr/bin/env bash
# vrecord's own preview (CLI `preview`, the GUI code path) on the GV-USB2
# while the Intensity playout switches PAL -> NTSC -> PAL -> NTSC.
# usage: vrecord-switch-test.sh LABEL VRECORD_EXE [PACKAGE_ROOT]
#   PACKAGE_ROOT: the vrecord package whose ffmpeg-ma the preview runs
#   (default: the installed one). The activity log is printed (--verbose).
set -u
LABEL=${1:?label}; EXE=${2:?vrecord exe}
PKG=${3:-/c/Users/$USERNAME/AppData/Local/Programs/vrecord}
AB=/c/Users/$USERNAME/AppData/Local/Temp/claude/s/763847598437/scratchpad/ab
OUT=$AB/$LABEL; mkdir -p "$OUT"; : > "$OUT/events.log"
FF=/c/Users/$USERNAME/AppData/Local/Programs/vrecord/bin/ffmpeg-ma.exe
DLOG=/c/Users/$USERNAME/AppData/Local/GV-USB2-Universal/gvusb2-dshow.log
FEEDS=$PKG/VrecordQt6-feeds.log
ev() { echo "$(date +%H:%M:%S.%3N) $*" >> "$OUT/events.log"; }
winkill() { local w; w=$(cat "/proc/$1/winpid" 2>/dev/null) || return 0; taskkill //F //PID "$w" >/dev/null 2>&1 || true; }
P=
play() {
    if [ -n "$P" ]; then winkill "$P"; wait "$P" 2>/dev/null; fi
    if [ "$1" = pal ]; then src="smptebars=size=720x576:rate=25"; f=tff; else src="smptebars=size=720x486:rate=30000/1001"; f=bff; fi
    "$FF" -nostdin -hide_banner -loglevel error -re -f lavfi -i "$src" -vf "setfield=$f" -c:v v210 -f decklink "Intensity Pro 4K" >/dev/null 2>&1 &
    P=$!; ev "playout $1 started"
}
DL0=$(wc -l < "$DLOG"); FL0=$(wc -l < "$FEEDS" 2>/dev/null || echo 0)
play pal
export PATH=/c/msys64/ucrt64/bin:$PATH VRECORD_PACKAGE_ROOT="$(cygpath -w "$PKG")"
( cd "$OUT" && "$EXE" --cli --scratch --verbose uvc-devices ";" set UVC_SIZE_CHOICE=Auto UVC_FPS_CHOICE=Auto ";" preview 42 > cli.txt 2>&1 ) &
CLI=$!
sleep 12; play ntsc
sleep 10; play pal
sleep 10; play ntsc
wait "$CLI"; ev "cli exited"
winkill "$P"; wait "$P" 2>/dev/null
tail -n +"$((DL0 + 1))" "$DLOG" > "$OUT/driver.log"
tail -n +"$((FL0 + 1))" "$FEEDS" > "$OUT/feeds.log"
echo "done: $OUT"
