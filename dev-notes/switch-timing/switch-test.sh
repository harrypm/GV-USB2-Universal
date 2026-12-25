#!/usr/bin/env bash
# GV-USB2 PAL/NTSC switch timing, driver only (no vrecord).
# Intensity Pro 4K analog out -> GV-USB2 Composite.
#   1. open-to-frame: 3 captures of 1 frame each on a steady PAL source
#   2. switch: a capture loop that restarts at once when the device ends the
#      stream (what vrecord does with size Auto), while the playout switches
#      PAL -> NTSC -> PAL; every event timestamped in events.log
# Only processes this script started are stopped (by their Windows PID).
# usage: switch-test.sh LABEL   (results in ab/LABEL/)
set -u
LABEL=${1:?label}
AB=/c/Users/$USERNAME/AppData/Local/Temp/claude/s/763847598437/scratchpad/ab
OUT=$AB/$LABEL
FF=/c/Users/$USERNAME/AppData/Local/Programs/vrecord/bin/ffmpeg-ma.exe
DLOG=/c/Users/$USERNAME/AppData/Local/GV-USB2-Universal/gvusb2-dshow.log
mkdir -p "$OUT"; : > "$OUT/events.log"; : > "$OUT/capture-err.txt"
ts() { date +%H:%M:%S.%3N; }
ev() { echo "$(ts) $*" >> "$OUT/events.log"; }
winkill() {   # winkill MSYS_PID : terminate that native process
    local w; w=$(cat "/proc/$1/winpid" 2>/dev/null) || return 0
    taskkill //F //PID "$w" >/dev/null 2>&1 || true
}
LOGSTART=$(wc -l < "$DLOG")

PLAY_PID=
play() {   # play pal|ntsc
    if [ -n "$PLAY_PID" ]; then winkill "$PLAY_PID"; wait "$PLAY_PID" 2>/dev/null; fi
    if [ "$1" = pal ]; then
        src="smptebars=size=720x576:rate=25"; field=tff
    else
        src="smptebars=size=720x486:rate=30000/1001"; field=bff
    fi
    "$FF" -nostdin -hide_banner -loglevel error -re -f lavfi -i "$src" -vf "setfield=$field" \
        -c:v v210 -f decklink "Intensity Pro 4K" > "$OUT/play-$1.txt" 2>&1 &
    PLAY_PID=$!
    ev "playout $1 started"
}

# ---- 1. open-to-frame on a steady PAL source
play pal; sleep 3
for i in 1 2 3; do
    t0=$(date +%s%3N); ev "open-to-frame $i start"
    "$FF" -nostdin -hide_banner -loglevel error -f dshow -i "video=GV-USB2" \
        -frames:v 1 -f null - 2>>"$OUT/capture-err.txt"
    t1=$(date +%s%3N); ev "open-to-frame $i done: $((t1 - t0)) ms (1 frame, incl. exit)"
    sleep 1
done

# ---- 2. switching with a restarting capture loop
STOP=$OUT/stop.flag; rm -f "$STOP"
CAP_PIDFILE=$OUT/capture.pid
(
    n=0
    while [ ! -f "$STOP" ]; do
        n=$((n + 1)); ev "capture $n start"
        "$FF" -nostdin -hide_banner -loglevel error -f dshow -i "video=GV-USB2" \
            -t 40 -f null - 2>>"$OUT/capture-err.txt" &
        echo $! > "$CAP_PIDFILE"
        wait $!
        ev "capture $n exited ($?)"
        sleep 0.15
    done
) &
LOOP=$!
sleep 6
play ntsc; sleep 8
play pal;  sleep 8
touch "$STOP"
sleep 0.5
winkill "$(cat "$CAP_PIDFILE")"
wait "$LOOP" 2>/dev/null
winkill "$PLAY_PID"; wait "$PLAY_PID" 2>/dev/null
ev "end"
tail -n +"$((LOGSTART + 1))" "$DLOG" > "$OUT/driver.log"
echo "done: $OUT"
