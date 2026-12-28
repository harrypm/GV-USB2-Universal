# Audio locked to the video clock (avlock)

**State: in libgvusb2, on by default on Windows (`RESAMPLE`) since 2026-12-28, off on
macOS and Linux until measured there. On a stick it holds the two together to 0.3 ms
while the stick's audio arrives whole. The hour-long captures of 2026-12-26 failed; on
2026-12-28 an hour with it on held flash and beep within 0.18 ms peak to peak (PAL, a
quiet PC) and another within 0.016 ms (NTSC, the PC in use), nothing lost in either.
Not yet measured: an hour on a busy PC.** In the long captures of 26 December
the stick's audio stream lost data on the
way in, and the lock's answer to that is audible and in one case left the file 620 ms
out. The cause was found on 2026-12-27 (the audio's USB queue ran dry while the host
was busy) and is filled in on Windows now. What still pulled the lock off after such a
pause was the video frames lost in it; avlock counts them in since 2026-12-28, and with
pauses of 50 to 450 ms put in on a stick it held within 0.3 ms. See
[On a stick](#on-a-stick-2026-12-26). The lock
(`src/libgvusb2/avlock.c`) runs inside
the library (see
[Where it is and how to turn it on](#where-it-is-and-how-to-turn-it-on)). The numbers
under [Results](#results) come from a model of the clocks and of USB delivery
(`tests/test-avlock.c`), not from a capture.

## The problem

The stick samples audio on its own crystal; the picture follows the source's sync.
Counted on their own, the two move apart: 80 ms per hour measured on Windows
([WINDOWS-DRIVER.md §7](WINDOWS-DRIVER.md#7-av-timing-offset-and-drift)), 117 ms per
hour on macOS ([MACOS-DRIVER.md](MACOS-DRIVER.md)). With a VCR the frame rate follows
the tape and the difference can be many times that.

## What avlock does

It converts the audio so that every frame period carries its nominal number of samples
(PAL 1920, NTSC 1601.6). The audio's own sample count is then the video clock, as with
a capture card's embedded audio.

1. **Two time filters.** Each stream gives (count, host time) pairs: frames completed,
   samples received. A delay-locked loop per stream (0.5 Hz) turns the jittery pairs
   into a smooth count-against-time line. An arrival more than 10 ms from where the
   line expects it is a held-up delivery and is left out. Frames that never arrived
   because the host held the video stream up for longer than its transfers in flight
   cover (no frame end, so no count) show as arrivals a whole number of frame periods
   late: three such in a row are counted in as lost frames, up to 0.5 s of them.
2. **A control loop.** At every audio chunk the two lines give the audio's distance
   from the video. A PI loop (critically damped; fast while acquiring, slow once
   locked) turns that into the conversion ratio, limited to ±0.6 %.
3. **The converter.** Either a 48-tap windowed-sinc interpolator at a continuously
   variable ratio (`RESAMPLE`), or nearest-sample (`SLIP`): every output sample is an
   input sample, and one is dropped or repeated when the clocks have moved a whole
   sample apart.

The first 3 s run at ratio 1 to measure the offset the streams start with; that offset
is what the lock then holds. A jump of more than 0.5 s is taken as a break, not as
drift: the offset is measured again instead of being pulled back.

## Where it is and how to turn it on

**Time stamps.** libgvusb2 gives every frame and every audio chunk a host time `t_ns`
(`gvusb2_frame`, `gvusb2_audio_chunk`, clock: `gvusb2_now_ns()`): the completion time of
the USB transfer that carried its end, taken back by the packets (video) or the samples
(audio) that followed in the same transfer and in the queue. It does not depend on when
the consumer's callback runs. These are the "wire" stamps of the simulation below.

**The lock.** With `gvusb2_audio_set_lock()` the library runs avlock itself: frame
times go in from the USB thread for every frame the stick completes (also the ones the
consumer does not take), the audio delivery thread converts each chunk, and the consumer
gets chunks of the size it asked for whose `pos` runs on the video clock. Nothing else
changes for the consumer.

**Default:** `RESAMPLE` on Windows, off on macOS and Linux (the library's default,
`audio.c`: the stops of the audio stream are filled in on Windows only, and the lock has
been measured on a stick only there).

| Where | How to set it |
|---|---|
| Windows, DirectShow devices (Vrecord, ffmpeg, OBS) | on unless set otherwise. Off: `reg add "HKCU\Software\GV-USB2-Universal" /v AudioLock /t REG_DWORD /d 0 /f` (0 = off, 1 or absent = resample, 2 = slip). Read when the audio starts. |
| `gvusb2-capture` | `--audio-lock off`, `resample` or `slip`; without it the library's default |
| Any program on libgvusb2 | `gvusb2_audio_set_lock()`, or the environment variable `GVUSB2_AUDIO_LOCK=resample`, `slip` or `off`, which overrides the rest |
| Linux kernel driver (V4L2 + ALSA devices) | not available: the two devices have their own time stamps, the lock would belong in the capture program |

What to expect:

- The first 3 s pass at ratio 1; the lock is reached about 23 s after both streams run.
- Audio without video passes unchanged (bit for bit). Starting or stopping the video
  does not interrupt the audio; the lock is taken again.
- On Windows the state is in `%LOCALAPPDATA%\GV-USB2-Universal\gvusb2-dshow.log`: when
  the audio starts (`lock to the video clock: resample`), when the state changes, every
  five minutes, and at the stop. `gvusb2-capture` prints it at the end. The `ratio`
  there is the stick's audio clock against the source in ppm: a measurement of the
  drift the lock is removing.

## The simulation

The host clock is the reference. The model has:

- the source's frame rate: an offset, a slow wander, a step (tape change)
- the stick's audio crystal: an offset, and a shift as it warms up
- USB as libgvusb2 uses it: one audio packet per 1 ms frame carrying what the crystal
  produced (47, 48 or 49 sample frames), 8 packets per transfer; video transfers of 64
  microframes (8 ms); completions 0.1 to 0.25 ms late, and up to 60 ms late during a
  host hiccup
- the 1 s audio ring and the 10 ms chunks cut from it
- lost frames, lost audio packets, a consumer stalled for 3 s, a signal break of 2 s

Two ways of time-stamping are compared:

- **wire**: the transfer's completion time, taken back by the packets (video) or
  samples (audio) that followed in the same transfer
- **callback**: the time the frame or chunk reaches the consumer, which is all a
  consumer of libgvusb2 had before the `t_ns` stamps

The error reported is the true one, from the model, not avlock's own figure: output
sample *m* plays at *m* / 48000 s; the model knows when it was taken and where the
video clock (frames completed × frame period) stood then. The difference, against its
value at the start of the capture, is the A/V error in the file.

## Results

`test-avlock`, default seed, gcc 16.2 on Windows x86-64, 2026-12-25. One simulated hour
each (one of four hours, one of five minutes). Errors are counted from 60 s on.

| Scenario | Stamps | No lock: drift at the end | Locked: worst error | Locked: rms | Ratio in use | Fastest ratio change in 1 s |
|---|---|---|---|---|---|---|
| PAL, deck (crystal 22 ppm slow) | wire | -79.2 ms | 0.10 ms | 0.08 ms | +22.0 ppm | 17 ppm |
| the same | callback | -79.2 ms | **8.77 ms** | 4.58 ms | +20.9 ppm | 948 ppm |
| the same, 4 hours, crystal warming up | wire | -275.4 ms | 0.11 ms | 0.09 ms | +19.1 ppm | 19 ppm |
| NTSC, deck (crystal 32.5 ppm slow) | wire | -117.0 ms | 0.10 ms | 0.08 ms | +32.5 ppm | 6 ppm |
| the same | callback | -117.0 ms | 1.23 ms | 0.63 ms | +32.7 ppm | 264 ppm |
| PAL, VCR (+350 ppm, ±150 ppm wander) | wire | -1322.3 ms | 1.57 ms | 1.04 ms | +366.9 ppm | 38 ppm |
| the same | callback | -1322.3 ms | 7.68 ms | 4.28 ms | +367.6 ppm | 964 ppm |
| NTSC, VCR (-280 ppm, ±100 ppm wander), crystal fast | wire | +1124.5 ms | 1.21 ms | 0.77 ms | -312.5 ppm | 30 ppm |
| Tape change at 20 min (+300 → -250 ppm) | wire | +160.8 ms | 1.57 ms | 0.72 ms | -50.9 ppm | 88 ppm |
| Rough host: hiccups, 1 % of frames lost, audio packets lost | wire | -511.3 ms | 0.72 ms | 0.40 ms | +142.0 ppm | 87 ppm |
| the same | callback | -511.3 ms | 8.91 ms | 4.67 ms | +142.4 ppm | 957 ppm |
| Consumer stalled 3 s (frames dropped, audio ring overrun) | wire | -79.2 ms | 0.08 ms | 0.06 ms | +22.0 ppm | 18 ppm |
| the same | callback | -79.2 ms | 8.93 ms | 4.57 ms | +20.8 ppm | 948 ppm |
| Signal break of 2 s | wire | +1920.8 ms | 0.09 ms after the break | 0.04 ms | +22.0 ppm | 18 ppm |
| PAL, deck, `SLIP` converter | wire | -79.2 ms | 0.10 ms | 0.08 ms | +22.0 ppm | 18 ppm |
| 5 minutes with tones through the converter | wire | -66.6 ms | 0.98 ms | 0.62 ms | +220.5 ppm | 25 ppm |
| PAL, deck, 5 % of audio packets 16 samples short (the next carries them) | wire | -79.2 ms | 0.09 ms | 0.06 ms | +22.0 ppm | 18 ppm |
| Host held up 300 ms: 4 frames lost without `seq` moving (added 2026-12-28; before the lost frames were counted in: 165 ms, 6037 ppm) | wire | -93.6 ms | 0.11 ms | 0.09 ms | +26.0 ppm | 17 ppm |
| the same | callback | -93.6 ms | 8.93 ms | 4.62 ms | +24.9 ppm | 947 ppm |
| NTSC, host held up 450 ms: 10 frames lost | wire | -117.0 ms | 0.08 ms | 0.07 ms | +32.5 ppm | 6 ppm |
| Host held up 1 s: 22 frames lost, more than 0.5 s, taken as a break | wire | -93.6 ms | 0.03 ms after it | 0.01 ms | +26.0 ppm | 19 ppm |

Every scenario reaches the locked state 23 s after the start (one: 36 s). The same runs
pass with ten other random seeds (`--seed 0` to `9`); the worst figures over those are
at most a quarter above the table's, most of them within 5 %.

The same table, figure for figure, comes out on Linux x86-64 (gcc 13.3), Linux arm64
(gcc 13.3) and macOS x86-64 (Apple clang 17). Where the offline tests ran
(2026-12-25, local runners):

| System | What ran |
|---|---|
| Linux x86-64, gcc 13.3 | test-avlock, test-audio-lock and test-assembler built with the address and undefined-behaviour sanitizers: all pass, nothing reported. `make` and `make check`, CMake and `ctest`: all pass, no compiler warnings. |
| macOS 15 x86-64, Apple clang 17 | `make` and `make check`: all pass, no compiler warnings. |
| Linux arm64, gcc 13.3 | test-avlock only (no libusb on that runner): passes. |
| Windows x86-64, gcc 16.2 (MSYS2) | the library, the three tests and `gvusb2-capture` built by hand: tests pass, no compiler warnings. The DirectShow sources were syntax-checked only. |
| Windows, cross-built on Linux (mingw-w64, gcc 13) | `gvusb2-dshow.dll` and `gvusb2-capture.exe` build and link. Not run. |

Again on 2026-12-28, with the gap filling (`audgap.c`, `test-audgap` added to the
sanitizer build) and the lost frames counted in (the `hold-*` rows): all four pass. The
sanitizer build stops at the first report and stopped at none.

None of this involves a stick; for that see [On a stick](#on-a-stick-2026-12-26).

The converter on its own, two tones at -1.9 dBFS, 16-bit in and out: signal to noise
92.9 to 93.1 dB at ratios of +22, -350 and ±6000 ppm, with tones from 997 Hz to
19 997 Hz, and 93.0 dB in the five-minute run while the loop moves the ratio. That is
the floor the two 16-bit roundings set. At ratio 1 the output is the input bit for bit.

## What the results say

1. **With wire time stamps the lock holds.** 0.1 ms on a stable source and 1.6 ms on
   the VCR model, where counting samples drifts 79 ms to 1.3 s in the hour.
2. **Callback time stamps are not good enough for PAL.** A PAL frame is 40 ms and a
   video transfer 8 ms, exactly 5 to 1, so a frame's arrival is late by a fixed part of
   8 ms that creeps as the source moves against the USB clock and then jumps back. The
   filter cannot tell that slow sawtooth from the clock: the true error swings by up to
   9 ms while avlock's own error reads close to zero, and at each jump the ratio moves
   by almost 0.1 %. NTSC frames are not a multiple of 8 ms, the pattern averages out,
   and callback stamps cost about 1 ms there. This is why libgvusb2 now hands out wire
   times and feeds the lock with them.
3. **Pitch.** With wire stamps the ratio moves by at most 20 ppm in a second on a
   stable source (0.03 cent), 40 ppm following a wandering VCR, and about 90 to 100 ppm
   at a tape change or on the rough host (0.17 cent). With callback stamps on PAL it is
   950 ppm (1.6 cents).
4. **The offset held is the one at the start**, to within what the clocks drift in the
   3 s at ratio 1: under 0.1 ms on a deck, about 1 ms on the VCR model. Most of the
   1.6 ms above is that fixed part.
5. **Lost frames, lost packets, late deliveries and a stalled consumer do not move
   it**, because frame numbers and sample positions keep counting through them.
6. **A signal break is not repaired.** When no frames complete, the frame count stops
   while the audio goes on; avlock takes the new offset and holds that one. The 2 s
   stay in the file. Filling the picture through a break is a separate job.
7. **`SLIP`** kept the same lock with 3800 samples dropped or repeated in the hour, one
   for every sample the clocks differ by.

## What the simulation does not show

- The delivery figures are assumed, not measured: how late libusb completions really
  are on each system, and how often and how long a host holds them up. (On the one
  Windows PC measured since: held up for 20 to 40 ms about once a second, where the
  model has a hiccup of up to 60 ms now and then.)
- The stick's audio packets are not all 192 bytes (measured on Windows: also 190, 194,
  126, 128 and 226). The model has packets that come 16 samples short with the next one
  carrying them, which changes nothing; how the real sizes are spread is not known.
- It assumes the stick passes the end of a frame to the bus with a constant delay.
- The VCR rates are assumptions on the wide side. The two deck rows carry the two
  measured drift figures, each from one short measurement on one stick.
- `tests/test-audio-lock.c` drives the library's own audio path (the ring, the time
  stamps, the lock, the cutting into chunks, video stopping and starting) with
  simulated clocks, in one thread. Real threads, real USB timing and the files the
  capture programs write are not tested.
- The limits in the test are the simulated results plus a margin. They keep the
  behaviour from getting worse; they are not a specification.

## On a stick (2026-12-26)

One stick, a DeckLink Intensity Pro 4K analog out as the source (its audio and video
share one clock), one Windows PC, one night. A white flash and a beep every 2 s and a
continuous 997 Hz tone, captured through the DirectShow devices with ffmpeg as Vrecord
does, and through `gvusb2-capture`. The rig, the tools and every run's report:
[dev-notes/av-lock](../dev-notes/av-lock/README.md).

**Without the lock** the audio runs 22.7 ppm slow against the picture (five runs, 45 s
to 20 min, PAL and NTSC: -22.63 to -22.77 ppm), 82 ms in an hour, as steady as the
method can see (3.9 us rms about a straight line over 20 min). No frame and no audio
was lost in those runs. The driver from before the time stamps gives the same.

**With the lock, while the audio arrives whole:**

| | Simulated (deck) | Measured |
|---|---|---|
| Locked after | 23 s | 23 s, every run |
| Flash against beep | worst error 0.10 ms | 0.18 to 0.30 ms peak to peak (resample, stretches of 70 s to 21 min), 0.32 ms (slip, 20 min) |
| Ratio change in 1 s | 17 ppm at most | 24 ppm rms, 79 ppm at most (0.14 cent) |
| While acquiring | | rate corrections up to about 630 ppm for 0.1 s, no step in the audio |
| `SLIP` | 3800 slips in the hour | 1.18 slips per second (1412 in 20 min); each is plain on a steady tone |
| Converter noise | 93 dB | not visible: the tone reads 51 dB against everything else with the lock off and on, the analog chain's floor here |

The lock wanders more than in the model (the ratio moves four times as fast), and
still by less than a hundredth of a frame.

**What went wrong.** In all three long runs with `RESAMPLE` the stick's audio lost
data on the way in: 1.99 s in 60 min (PAL, 50 losses of 13 to 156 ms), 0.56 s in 30 min
(NTSC, one burst), about 0.25 s in 10 min (`gvusb2-capture`). The bytes are missing at
the USB callback, before the lock, and no packet reports an error. The lock then does
what it was built to do with an offset: it pulls the audio back at its limit of 0.6 %,
12 ms every 2 s, which lowers the pitch by a tenth of a semitone for as long. When a
burst passed 0.5 s (0.62 s in 15 s, six minutes into the PAL hour) it took it for a
break in the signal and measured the offset anew: that file is 620 ms out from there to
the end. The NTSC and `gvusb2-capture` files end in sync, with the repairs in them.

**What is known about the loss, and what is not:**

- The library's own transfer callbacks take 0.05 ms and wait for no mutex.
- On that PC the USB completions of both endpoints stop for 20 to 40 ms about once a
  second, in every mode, also with nothing played out; 69 ms was seen once. The audio
  endpoint has 64 ms of transfers in flight, the video endpoint 128 ms, and the video
  lost nothing. A gap longer than the audio's 64 ms would lose audio without an error.
  That it is what happened has not been shown.
- The loss did not return: afterwards the `gvusb2-capture` chain ran 400 s and six
  times 10 min with `RESAMPLE`, half of them with 32 audio transfers in flight instead
  of 8, and lost nothing either way. So neither the cause nor a cure is established.
- The runs with the lock off (30 min) and with `SLIP` (20 min) lost nothing. Whether
  that is the mode or the hour of the night is not known. With the lock off such a
  loss would stay in the file as a step in the offset, and nothing would report it.
- Point 5 under "What the results say" holds for losses that are counted (frame
  numbers, packets flagged as lost). This one is not counted anywhere.

**The offset at the start was not repeatable** (lock on or off, old driver or new):
about 16 ms audio early when the video starts at once, about 18 ms late when the stick
has to lock first (700 ms), single starts 7 ms either side.

### 27 December: where the audio went

Details and every record: [dev-notes/av-lock](../dev-notes/av-lock/README.md#2026-12-27-where-the-audio-went-and-the-start-offset).

**The cause.** With the event thread held up on purpose inside an audio callback, the
audio stream stops on the bus as soon as the pause is longer than the transfers in
flight cover (8 transfers, 64 ms, then): a 60 ms pause lost 27 ms of audio, 100 ms lost
93 ms, 150 ms lost 147 ms. No packet is flagged and every transfer comes back with its
usual size. The transfers queued after a stop start 5.3 ms apart (libusb's fallback
when WinUSB cannot continue the stream), which loses more on top. The pauses measured
on that PC (20 to 40 ms once a second, up to 77 ms) cross 64 ms now and then, which
fits the losses of 13 to 156 ms in the long runs. Why only the `RESAMPLE` runs had them
is still not known.

**The start offset** had the same cause. The first round of transfers of every stream
is queued that way too, and with 8 in flight the first 100 ms lack 38 ms of audio. The
bus-time anchoring alone left two groups (-32 to -27 ms when the audio pin anchored in
that stretch, 0 to +1 ms when it did not).

**What changed (libgvusb2, Windows only):** the first round of audio transfers is not
used; a stop is found from the callback times and filled with silence, and a transfer
that comes back short is made up (`src/libgvusb2/audgap.c`, `tests/test-audgap.c`;
counted as `holes` / `hole_frames`). The queue stays at 8 transfers (64 ms): 16 were
tried and made the stick swap left and right (below). Measured with the lock off:

| | Before | After |
|---|---|---|
| Start offset, audio - video at the first flash | -32 to +1 ms (two groups) | -0.8 to +1.3 ms (30 starts: 11 with 8 transfers, 19 with 16; PAL and NTSC, quick and slow) |
| Pauses of 30 to 500 ms put in | lost up to 147 ms each (8 transfers), kept as a step | within 0.07 ms after each |
| Cost | | the first 104 ms of audio after a start are not delivered |

**With `RESAMPLE`** the lock still went off after the longer pauses (28 ms each after
200 and 300 ms). Not because the silence goes in about 0.2 s late (the time filter
leaves those arrivals out), but because of the video frames lost in the same pause: the
video's queue covers 128 ms, frames lost without a frame end leave no count, and the
lock pulled the audio after them. Since 2026-12-28 avlock counts them in (see
[What avlock does](#what-avlock-does)). On the stick, the library alone, pauses of 50,
100, 140, 200, 300 and 450 ms put in, lock on: within -0.09 to +0.26 ms after each and
locked at the end; the avlock before, run right after, ended 192 ms out and still
acquiring. In the model: the `hold-*` rows of `test-avlock` and the stop cases of
`test-audio-lock`.

**Also seen: the stick swaps left and right.** The levels show it happens after the
stick's ADC; the old driver then gets the same, a USB reset does not clear it,
unplugging does. The stick keeps it from one capture to the next. After an unplug it
came back after one capture with 16 transfers in flight and after 11 with 8, and once a
stop of the stream on the bus (a 300 ms pause put in) turned it back in the middle of a
capture. What sets it, and whether the stick can be reset without unplugging it, is not
known; the driver cannot see it in the data. It could not be brought on on purpose:
on 2026-12-28, 160 start/stop cycles of the library and 16 DirectShow captures, with 8
and with 16 transfers, all kept the order. Details in the dev notes.

## Still to do

1. Long captures with the lock on while the PC is busy enough for the stops to happen:
   does `holes` count what is lost, and does the file stay in sync? Done so far,
   2026-12-28, an hour each, nothing lost and 0 frames missing in all three: PAL lock
   off -83 ms by the end as the clocks drift; PAL lock on -0.03 to +0.18 ms all through;
   NTSC lock on (the PC in use, how busy not measured) -0.64 to -0.61 ms. Locked after
   23 to 24 s and never out of it.
2. Lost video frames are counted in only up to 0.5 s; longer hold-ups are taken as a
   break (the offset measured anew, the same audio comes out).
3. The left/right swap: what sets it in the stick, and whether a register resets it
   without unplugging (the I2S input and the ADC's GPIO lines did not). Switching the
   I2S input off at each stop was tried; the swap did not come either way in 176
   starts, so that says nothing yet.
4. macOS and Linux: whether their first round and their stops behave the same (the
   changes are Windows only until measured). The time stamps' own jitter (`stamp-dump`,
   built and not run).
5. An hour with nothing lost and the lock on before it can be on by default. A VCR as
   the source has not been tried at all. A signal break (see 6 above).

## Run it

```
make check                          # test-avlock and test-audio-lock with the other offline tests
tests/test-avlock --seed 5          # other random numbers
tests/test-avlock --trace pal-vcr   # one scenario, one line per second
tests/test-audio-lock               # the library's audio path with the lock
```

Without the rest of the build:

```
cc -O2 -std=c11 -Isrc/libgvusb2 -o test-avlock tests/test-avlock.c src/libgvusb2/avlock.c -lm
```
