#!/usr/bin/env bash
# GV-USB2 live PAL/NTSC switch (2026-12-09): ONE capture runs through the
# changes. The driver switches the running capture when the receiver accepts
# the new format; ffmpeg-ma's dshow input does with -allow_format_change 1.
# Intensity Pro 4K analog out -> GV-USB2 Composite.
#   capture: video + audio, every frame logged by showinfo (time + size),
#            scaled to a fixed 720x540 as VrecordQt6's preview does
#   playout: PAL, then NTSC / PAL / NTSC every 8 s
# Only processes this script started are stopped (by their Windows PID).
# usage: live-switch-test.sh LABEL [FFMPEG]   (results in ab/LABEL/)
set -u
LABEL=${1:?label}
AB=/c/Users/$USERNAME/AppData/Local/Temp/claude/s/763847598437/scratchpad/ab
OUT=$AB/$LABEL
FF=${2:-/c/Users/$USERNAME/AppData/Local/Temp/claude/s/763847598437/scratchpad/vrecord-pkg-dev/bin/ffmpeg-ma.exe}
PLAYFF=/c/Users/$USERNAME/AppData/Local/Programs/vrecord/bin/ffmpeg-ma.exe
DLOG=/c/Users/$USERNAME/AppData/Local/GV-USB2-Universal/gvusb2-dshow.log
mkdir -p "$OUT"; : > "$OUT/events.log"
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
    "$PLAYFF" -nostdin -hide_banner -loglevel error -re -f lavfi -i "$src" -vf "setfield=$field" \
        -c:v v210 -f decklink "Intensity Pro 4K" > "$OUT/play-$1.txt" 2>&1 &
    PLAY_PID=$!
    ev "playout $1 started"
}

play pal; sleep 3
ev "capture start"
"$FF" -nostdin -hide_banner -loglevel info -fflags nobuffer \
    -f dshow -rtbufsize 1024M -thread_queue_size 1024 -allow_format_change 1 \
    -i "video=GV-USB2:audio=GV-USB2 Audio" \
    -map 0:v:0 -vf "showinfo,scale=720:540:flags=fast_bilinear,setsar=1,format=bgra" -an -t 38 -f null - \
    -map 0:a:0 -c:a pcm_s16le -t 38 -f wav "$OUT/audio.wav" \
    > "$OUT/capture-out.txt" 2> "$OUT/capture-err.txt" &
CAP=$!
sleep 6;  play ntsc
sleep 8;  play pal
sleep 8;  play ntsc
sleep 8
wait "$CAP"; ev "capture exited ($?)"
winkill "$PLAY_PID"; wait "$PLAY_PID" 2>/dev/null
ev "end"
tail -n +"$((LOGSTART + 1))" "$DLOG" > "$OUT/driver.log"
echo "done: $OUT"
