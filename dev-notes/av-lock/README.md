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
| `stops/` | 27 December: `test-injection.patch` (switches to hold the event thread up for set times, `GVUSB2_DBG_STALL`, `GVUSB2_DBG_STALL_START`; print packet sizes, `GVUSB2_DBG_PKTS`; toggle the ADC lines, `GVUSB2_DBG_I2S`; log each padding and hole; never for a release), `holetest.c` (the library alone: each chunk's position, bus time and level), `holestats.py`, `stall.py`, `startfill.py`, `padwhere.py`, `bytehist.py`, `chanflip.py`, `chan.py`, `dc.py`, `usbreset.c`. |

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

## 2026-12-27: where the audio went, and the start offset

Same rig and stick. Drivers: the 9465064 build, then the working tree with the changes
below. The test builds were single programs in the session's temp folder.

### Holding the event thread up on purpose

The library alone, playout running, the event thread held inside an audio callback for
a set time once every 6 s. Audio lost per pause, code before the fix
(`results/stops-injected-before-fix.txt`):

| In flight | No loss up to | Pause -> audio lost |
|---|---|---|
| 3 transfers (24 ms) | 10 ms | 20 -> 26.7, 30 -> 40.0, 40 -> 49.3, 60 -> 70.7, 100 -> 108.0 ms |
| 8 (64 ms, the default until now) | 50 ms | 60 -> 26.7, 70 -> 53.3, 80 -> 53.3, 100 -> 93.3, 150 -> 146.7 ms |
| 32 (256 ms) | 200 ms | 250 -> 26.7, 270 -> 53.3, 300 -> 120.0, 400 -> 266.7 ms |

No packet was flagged and no transfer failed (`iso_err 0`); every transfer came back
with its usual size. After a stop each transfer queued again starts about 5.3 ms after
the one before (callbacks 13 ms apart instead of 8) with its first packet short (128 of
192 bytes). That is libusb's fallback when WinUSB cannot continue the stream
(`ContinueStream`, libusb's windows_winusb.c), and it loses more than the pause.

So a pause of the event thread longer than the audio transfers in flight stops the
stream on the bus, and that audio is gone without a trace. The pauses measured on this
PC on 26 December (20 to 40 ms about once a second, 77 ms at most) cross 64 ms now and
then, which fits losses of 13 to 156 ms in the long runs. Why the runs with the lock
off and with `SLIP` had none is still not known.

Without any pause put in, 90 s each with 3, 5, 8 and 32 in flight lost nothing
(`results/queue-depth-90s.txt`), but the PC was quiet then: no pause over 20 ms in any
of them except at the stop.

### The start of every stream

The first round of transfers is queued the same way: 13 ms apart, first packet short
(`results/start-first-round.txt`). With 8 in flight the first 100 ms lack 38 ms of
audio. A DirectShow pin that anchors its first sample in that stretch places the whole
file's audio that much early. With the bus-time anchoring of 9465064, 8 starts
(`results/anchor-*.txt`):

| Video started in | Audio - video at the first flash |
|---|---|
| 15 to 32 ms (the audio pin anchors in the first round) | -31.7, -31.7, -31.8 (PAL), -27.3, -27.3 ms (NTSC) |
| 718 to 734 ms (the first round is over by then) | +0.3, +1.2, +0.4 ms |

### The changes (src/libgvusb2, Windows only)

- The first round of audio transfers is not used: the audio starts with the second,
  104 ms after the audio start (208 ms with 16 in flight).
- 16 audio transfers in flight (128 ms, as the video) instead of 8, at first. Taken
  back the same evening (see "After unplugging"; the reason given there did not hold,
  see 2026-12-28).
- `audgap.c`: a stop is found from the callback times (every callback of a window of
  24 at least 4 ms later than the row of transfers allows) and filled with silence; a
  transfer that comes back more than 32 bytes short is made up at once. Counted in
  `gvusb2_audio_stats.holes` and `hole_frames`, and in the driver log. Model test:
  `tests/test-audgap.c`.

On macOS and Linux only the number of transfers changes: nothing has been measured
there.

### Measured with the changes

With 16 transfers in flight (for 8, see "After unplugging"):

- **Start offset**, 10 starts through the DirectShow devices, lock off
  (`results/fix2-*.txt`): audio - video at the first flash **-0.81 to +1.30 ms**, PAL and
  NTSC, video started in 15 to 31 ms (3 starts) or 734 to 735 ms (7). Drift -22.49 to
  -22.76 ppm. No frame missing, no gap in the audio time stamps. A 30 s run with the
  final build (`results/final-pal.txt`): -0.81 ms. In the file the audio now begins up
  to 133 ms after the picture on a quick start (the first round is gone).
- **Pauses put in**, lock off, 16 in flight (`results/stops-injected-fix.txt`): eight
  pauses of 50 to 500 ms; audio time against bus time after each within -0.43 to
  +0.29 ms of before; 67 s ending at -0.09 ms. A first version that filled the stops but
  did not make up short transfers ended at -23.4 ms (-0.3 to -6.1 ms per pause).
- **With `RESAMPLE` it is not fixed**: the silence goes in about 0.2 s after the gap,
  the lock has started pulling by then, and after pauses of 200 and 300 ms it was 28 ms
  out each time and still acquiring at the end. Either the delivery waits until the
  detector has seen past a stop, or the lock does not chase errors that come and go.
  (Neither: it was the video frames lost in the pauses, fixed 2026-12-28, see there.)
- `hole_frames` shows 4 to 6 ms on every capture: that is the stop of the capture, when
  stopping the video holds the audio transfers up (callbacks 26 ms apart) and they come
  back short (`results/padding-at-the-stop.txt`). It is in no file.

### The stick started swapping left and right

From about 20:20 on (the last runs checked with the right order ended at 19:47; the
runs in between were not checked) the stick delivers the channels swapped: the beep
arrives on the right. The driver of 25 December gives the same. The levels show where:
the two analog paths differ by about 3.5 % in gain, and the beep (peak 9250, before
9242 to 9253) and the tone (4457, before 4453 to 4455) kept theirs; a swapped cable
would have moved both. So the samples are paired the other way after the ADC, in the
stick. Every packet is a whole number of frames (`results/bytes-per-transfer.txt`).

Not changed by: a libusb device reset (libusbK's reset), turning the I2S input off and
on (three times), 24 stream stops of 100 to 1000 ms (`results/channel-swap.txt`).
Toggling the ADC's two GPIO lines once gave the right order for a moment. Whether
unplugging the stick clears it is the next test. A driver cannot see this in the data;
`avtest-run.ps1` now finds the beep on either side and says so in its report (the
timing is not affected).

### After unplugging (22:00 to 22:17)

- **Unplugging the stick cleared the swap**: three audio-only captures in the right
  order (`results/channel-swap.txt`, end).
- **With 16 transfers in flight it came back after one capture**: the first DirectShow
  capture was in the right order, the next seven swapped (`results/replug-*.txt`).
  Each capture was one way throughout (tone level steady in every 0.1 s block), so it
  happens between captures: at a stop, or in the first round of the next start, whose
  audio is not used.
- **Unplugged again, the same code built with 8 transfers in flight** (only the macro
  differs): 8 DirectShow captures (`results/q8-*.txt`), then 8 pauses of 30 to 500 ms
  put in (`results/stops-injected-fix-8.txt`), then a capture: the right order in all of
  them. So it looked as if the stops do not cause it and the deeper queue does (it did
  not hold: the swap came with 8 too, and a stop once changed it, see 2026-12-28). The
  swap that evening first showed after runs with 16 and with 32 in flight.
- With 8 in flight: start offset -0.80 to +1.34 ms over the 8 captures, the audio
  beginning 24 to 38 ms after the picture on a quick start; pauses of 30 to 500 ms
  within -0.07 to +0.03 ms afterwards (the stops are filled: 59 holes, 1434 ms of
  silence in 67 s). `hole_frames` at the stop of a capture: 2.3 to 3.4 ms.
- The default is 8 again (`internal.h`, with the reason). Final build, three captures
  (`results/final8-*.txt`): the right order, -0.11 to +0.36 ms, no frame missing, drift
  -22.39 to -22.53 ppm.

## 2026-12-28: an hour, the lock against lost frames, the swap again

### An hour, lock off (01:50 to 02:50)

Installed build 82e398b (8 transfers), PAL, DirectShow, 3600 s
(`results/long8-pal-off-60m.txt`): 90 001 frames, none missing; 3600.000 s of audio with
no gap in its time stamps, `holes=0` (3.3 ms of silence at the stop, as always); the
tone shows no step (largest 2.3 us between 0.1 s blocks) and a steady -23.08 ppm
(-83.1 ms by the end); flash to beep +0.19 ms at the start. The PC was quiet (night;
builds and editing in between). The first hour on this PC with nothing lost.

**The channels were swapped from the start**, although the capture before (22:16,
`final8-03`) had them right and nothing used the stick in between (driver log). So 8
transfers do not keep the order either.

### The lock against a stop: it was the lost video frames

- Model first (`tests/test-audio-lock.c`, new cases): a stop of the audio stream,
  filled in 200 ms late as `audio.c` does, with the video on time or delivered late:
  the lock stays within 0.03 ms. With the video frames of the stop lost and `seq` not
  moving for them: 172 ms off, ratio swinging by 6000 ppm. So the late fill was not
  the trouble; the frames lost while the host was held up were. The video's queue
  covers 128 ms; the earlier stick runs show the loss: 1951 frames over 79.5 s where
  1987 were due, with `dropped 0, partial 0`.
- avlock now counts them in (36c72c5): the frames after such a hold-up arrive a whole
  number of frame periods late for their `seq`; three in a row the same = that many
  lost, up to 0.5 s of them; more is still taken as a break (resync).
- Simulation (`results/test-avlock-hold.txt`): host held up 300 ms (4 frames lost):
  before 165 ms worst and ratio steps of 6000 ppm; now 0.09 to 0.11 ms with wire stamps
  (4 seeds). 450 ms, NTSC (10 frames): 0.08 to 0.10 ms. 1 s: a resync, as before.
- On the stick (`results/stops-injected-lock-8.txt`), the library alone, 8 transfers,
  `RESAMPLE`, pauses of 50, 100, 140, 200, 300, 450 ms: audio against bus time within
  -0.09 to +0.26 ms after each; locked at the end, +0.02 ms, no resync. The avlock
  before, run right after with the same pauses: -192 ms at the end, still acquiring at
  -6000 ppm.

### The swap again

The first of those two runs started swapped (as the hour run had left it), and the
300 ms pause turned the order back in the middle of the capture (64.8 s). The next run,
a new process, started in the right order and kept it. So a stop of the stream on the
bus can change the pairing, and the stick keeps the result from one capture to the
next. It is rare that way: 24 stops of 100 to 1000 ms in the swapped state changed
nothing, nor did 8 of 30 to 500 ms in the right one. After an unplug it came back after
one capture with 16 in flight (7 of 7 then swapped) and after 11 with 8. Open: whether
the stop at the end of a capture is where it mostly happens, and whether a register
resets the pairing (turning the I2S input off and on and the ADC's GPIO lines did not).
The driver still cannot see it in the data.

### An hour, lock on (02:59 to 03:59)

Installed: 36c72c5 (8 transfers, the lost frames counted in; dll 8F47E082A41DDD16...),
`RESAMPLE`, PAL, DirectShow, 3600 s (`results/long8-pal-resample-60m.txt`): locked 23 s
after the start and never out of it (no resync, ratio +19.7 to +21.1 ppm in the
5-minute log lines); flash to beep -0.027 to +0.181 ms over the hour (+0.151 at the
start, +0.083 at the end); by the tone -0.005 ppm against the source, rms 40 us about
the line, largest step 2.2 us. 90 001 frames, none missing; no gap in the audio time
stamps; `holes=0`; channels in the right order. Nothing was lost in this hour, so the
counting in of lost frames did not come into it; that is shown by the pauses put in
above. The 26 December hour (`results/long-pal-resample-60m.txt`) ended 375 ms out
after losses.

### An hour, lock on, NTSC (17:21 to 18:21)

The same build, `RESAMPLE`, NTSC, DirectShow, 3600 s, while the PC was in use
(`results/long8-ntsc-resample-60m.txt`): locked 24 s after the audio start and never
out of it (ratio +22.9 to +23.9 ppm in the 5-minute lines); flash to beep -0.640 to
-0.608 ms over the hour, 0.016 ms peak to peak; by the tone -0.001 ppm against the
source, rms 2.7 us about the line. 107 893 frames, none missing; no gap in the audio
time stamps; `holes=0`; channels in the right order. How busy the PC was is not known:
the load sampler got nothing, as Windows' performance counters fail on this PC
(`Get-Counter`: c0000bb8; the WMI performance classes are missing). The -0.6 ms is the
offset the capture started with, which the lock keeps (start offsets over 30 starts:
-0.8 to +1.3 ms).

### Trying to bring the swap on (18:23 to 18:53)

The driver switches the stick's I2S input on at every start and never off (the kernel
driver neither), so between captures the stick keeps sampling with nobody reading. If
its buffer dropped a single 16-bit sample when full, the pairing would flip and stay so
until the power goes. Test: the same with the I2S input switched off before the
transfers are cancelled (test builds only, `GVUSB2_DBG_STOPMODE=1`).

- `swap/swaptest.c`, the library alone: open, PAL, audio and video for 3 s, stop,
  close, 3 s idle; 40 cycles each with 16 and with 8 transfers, the stop as it is and
  with the I2S input off (`results/swap-library-cycles.txt`): **all 160 in the right
  order**, no change between or within cycles.
- DirectShow, where both swaps at a capture boundary happened, with 16 transfers (7 of
  7 swapped there on 27 December): 8 captures with the I2S input off at the stop, then
  8 without (`results/swap-dshow-ab.txt`): **all 16 in the right order**.
- So it could not be brought on, and the test says nothing for or against the I2S
  idea. Switching I2S off first also makes the last transfers come back nearly empty:
  about 128 ms of silence put in at the stop instead of 5 ms. Not adopted.
- What is known stays: it is a state of the stick, it turned up between captures (twice)
  and once in a stop of the stream (back), unplugging clears it, and it is rare enough
  that 176 starts in a row did not show it.

## Files in `results/`

`*.txt` is the report of each run (with the driver log's lines about the lock);
`long-*.curve.csv` is the tone-derived audio time error and the nearest flash-to-beep
offset every 10 s; `sequence.txt` the times of the long runs; `locktest-*.txt` and
`ab-queue.txt` the callback timing. In the reports of the runs that lost audio, the
tone figures ("audio clock against the source", the worst blocks) are not usable: at a
ratio of 0.6 % the tone leaves the 0.1 s analysis window. The flash and beep figures
and the driver's counts are.
