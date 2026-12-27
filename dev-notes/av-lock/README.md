# Audio lock measured on a stick (2026-12-26)

What was measured, with what, and the raw reports. The conclusions are in
[docs/AV-LOCK.md](../../docs/AV-LOCK.md#on-a-stick-2026-12-26).

## Rig

- Windows 10 workstation, GV-USB2 on libusbK (video) and WinUSB (audio), driver built
  from `av-lock` 9bd0e87 with MSYS2 UCRT64 gcc 16.2 (the documented build).
- Reference: DeckLink Intensity Pro 4K analog out into the stick's composite and line
  inputs, played with ffmpeg's decklink output. The DeckLink clocks its audio and its
  video from one clock.
- Pattern: black, a white box for one frame every 50 (PAL) or 60 (NTSC) frames; left
  channel a 40 ms 1 kHz beep starting with the flash frame; right channel a continuous
  997 Hz tone. Flash and beep coincide in the source on both standards.
- Capture: ffmpeg's dshow input with Vrecord's flags
  (`-rtbufsize 1024M -thread_queue_size 1024 -i "video=GV-USB2:audio=GV-USB2 Audio"`),
  or `gvusb2-capture --mkv | ffmpeg -f matroska`. No video is stored: the picture is
  reduced to the mean luma of a 64 x 64 patch per frame while capturing. The audio is
  kept as FLAC until it is reduced, then deleted.

One stick, one reference, one PC, one night.

## Tools

| File | What it does |
|---|---|
| `avtest-run.ps1` | One measured capture: playout, capture, reduction, report. Sets the `AudioLock` registry value for the run and puts it back. Stops only the processes it started. |
| `avtest-sequence.ps1` | The long runs one after the other. |
| `avtest-reduce.c` | Audio to two small tables: beep onsets (left), and the phase of the tone against 997 Hz per 0.1 s (right). `gcc -O2 -o avtest-reduce avtest-reduce.c -lm` |
| `avtest-stats.py` | The report: frames and gaps, flash against beep, the tone's phase as the audio clock against the source to a fraction of a sample. No dependencies. |
| `callback-timing/` | libgvusb2 with one record per USB transfer callback (`callback-timing.patch`, applies to 9bd0e87), a test program on the library alone (`locktest.c`), the dump for `gvusb2-capture` (`dbgdump.c`), the statistics (`cbstats.py`) and the queue-depth A/B (`ab-queue.ps1`). |
| `stamp-dump.c`, `stamp-stats.py` | Writes out the `t_ns` of every frame and chunk and their scatter about a line. **Built, not run yet** (the session ended first). |

Two ways of reading the same capture are used and they agree to 0.01 ppm on every
clean run: the beep against the flash frame's time stamp, and the tone's phase against
the audio sample count.

Sign: "audio - video" above zero means the sound comes after the picture.

## Runs

Lock off (the DirectShow path unless noted):

| Run | Length | Drift, audio against video | Frames missing | Audio lost |
|---|---|---|---|---|
| PAL | 45 s | -22.70 ppm | 0 | none |
| PAL, the 10 December driver (before the time stamps) | 45 s | -22.77 ppm | 0 | none |
| NTSC | 45 s | -22.63 ppm | 0 | none |
| PAL | 20 min | -22.66 ppm (-81.6 ms/hour) | 0 | none |
| NTSC | 10 min | -22.77 ppm (-82.0 ms/hour) | 0 | none |

Over the 20 minutes the tone's phase stays within 3.9 us rms of a straight line: the
stick's audio clock against the DeckLink's is that steady.

Lock on:

| Run | Length | Reached "locked" | Flash to beep, peak to peak | What else |
|---|---|---|---|---|
| PAL resample | 150 s | 23 s | 0.29 ms from 60 s on | tone: 0.30 ms, rate over 1 s 24 ppm rms, 79 ppm at most |
| PAL slip | 75 s | 23 s | 0.07 ms from 60 s on | 280 slips |
| PAL resample, `gvusb2-capture` | 75 s | (end line was wrong, see below) | 0.08 ms from 60 s on | |
| PAL slip | 20 min | 23 s | 0.32 ms from 30 s on | 1412 slips (1.18 per second), no audio lost |
| **PAL resample** | **60 min** | 23 s | 0.18 ms from 30 to 100 s, **then lost** | 50 losses of audio between 107 s and 3386 s (13 to 156 ms each), 1.99 s in all; one burst of 0.62 s in 15 s was taken as a new offset: the file ends 620.8 ms out |
| **NTSC resample** | **30 min** | 23 s | 0.25 ms from 30 to 350 s, 0.30 ms from 500 s on | 0.56 s of audio lost at 369 to 374 s, repaired; the playout's own pattern jumped by 10 frames at the same moment |
| **PAL resample, `gvusb2-capture`** | **10 min** | | up to 35 ms out during repairs | 10 losses between 41 s and 499 s, about 0.25 s in all, all repaired |

While acquiring (3 to 23 s) the largest change between 5 ms windows of the tone was
3.1 us, a rate correction of about 630 ppm for 0.1 s: no step, no click. Tone against
everything else per 0.1 s block: 51 dB with the lock off and with resample on, which is
this analog chain's floor, so the converter's own figure cannot be seen here. With slip
on, blocks drop to 22 to 26 dB where a sample is dropped or repeated.

## The lost audio

- It is lost before the lock: the bytes libgvusb2 counts at the USB callback fall short.
  Every clean run is short of 47 998.9 Hz x time by the same 150 ms (the start); the
  60 min resample run by 1.99 s more, the NTSC one by 0.56 s more. No packet carries an
  error and none is empty (`iso_err=0`).
- What the lock does with it: a hole makes the audio early by its length; the lock
  pulls it back at its limit of 0.6 % (12 ms every 2 s), which lowers the pitch by a
  tenth of a semitone for that long. A burst of more than 0.5 s is taken as a break and
  the offset is measured anew, which is the permanent 620 ms.
- With the lock off a hole would stay in the file as a step in the A/V offset, and
  nothing would report it. None occurred in the 30 minutes of lock-off runs.
- Where the time goes: the library's own transfer callbacks take 0.05 ms (3.6 ms at
  most on the library alone, one of 24 ms in the capture chain) and no mutex was
  waited for. On this PC the USB completions of both endpoints
  stop for 20 to 40 ms about once a second, in every mode and also with no playout
  running; one gap of 69 ms was seen. The audio endpoint has 8 transfers of 8 ms in
  flight (64 ms), the video endpoint 16 (128 ms), and the video lost nothing.
- **Not established:** that a gap longer than 64 ms is what loses the audio, and why
  all three long resample runs lost audio while the off and slip runs (50 min together)
  did not. The loss did not come back afterwards: 400 s and then six 10 min runs of the
  `gvusb2-capture` chain with resample (three with 8 audio transfers in flight, three
  with 32) lost nothing. A run with 3 and 5 transfers, to force it, was cut off.

`results/ab-queue.txt`: in those, the largest "audio cb to audio cb" values (77 ms with
8 transfers, 253 to 289 ms with 32) and the "missing" figure of the 32-transfer runs
are the stop, when the cancelled transfers come back.

## The offset at the start

The fixed offset is not the same from one capture start to the next, lock on or off,
old driver or new:

| How long the video took to start | Runs | Audio - video at the first flashes |
|---|---|---|
| 15 to 32 ms | 11 | -9.7 to -23.5 ms, mean -15.8 ms |
| 78 ms | 1 | +5.9 ms |
| 703 to 765 ms (the stick had to lock again, e.g. after a standard change) | 8 | +12.3 to +24.4 ms, mean +18.5 ms |

Each DirectShow pin put its first sample at "now, less one frame or one chunk" when it
reached the pin's thread. A change that anchors both to the bus time stamps is in the
branch; it compiles and has not been measured.

The 8 December note in WINDOWS-DRIVER.md 7 has the audio 14.1 ms after the picture; this
pattern reads it about 15 ms before on a quick start. Both drivers give the same on this
pattern, so the difference is in the two test patterns (then testsrc2 through
tinterlace). Which one is right is open.

## Other findings

- `gvusb2-capture`'s end line always said "not locked": it asked after stopping the
  video, which puts the lock back to measuring. Fixed in the branch.
- With the lock on, an audio chunk carried the time stamp of the input chunk it was
  completed from, up to a chunk (10 ms) later than its own last sample. Fixed in the
  branch, with a check in `tests/test-audio-lock.c` that fails on the old code.

## Files in `results/`

`*.txt` is the report of each run (with the driver log's lines about the lock);
`long-*.curve.csv` is the tone-derived audio time error and the nearest flash-to-beep
offset every 10 s; `sequence.txt` the times of the long runs; `locktest-*.txt` and
`ab-queue.txt` the callback timing. In the reports of the runs that lost audio, the
tone figures ("audio clock against the source", the worst blocks) are not usable: at a
ratio of 0.6 % the tone leaves the 0.1 s analysis window. The flash and beep figures
and the driver's counts are.
