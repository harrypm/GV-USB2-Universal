# PAL/NTSC switch timing (2026-12-09)

Rig: Intensity Pro 4K analog out -> GV-USB2 Composite; bars played with ffmpeg's
decklink output (PAL 720x576 tff, NTSC 720x486 bff, v210). The scripts keep their
outputs in the session scratchpad of that day (`AB=` at the top): change it to run them
again. They stop only the processes they started (by Windows PID).

- `switch-test.sh LABEL` — driver only: 3 one-frame captures (open-to-frame), then a
  capture loop that restarts at once when the device ends the stream while the playout
  switches PAL -> NTSC -> PAL.
- `first-frame-test.sh LABEL` — SATAVG / YAVG of the first frames of the first capture
  after a standard change and of the one after it (the settle check).
- `vrecord-switch-test.sh LABEL EXE [PACKAGE_ROOT]` — VrecordQt6's own preview
  (`--cli --scratch --verbose preview 42`, size + rate Auto) while the playout switches
  3 times; PACKAGE_ROOT picks the vrecord package whose ffmpeg-ma it runs.
- `live-switch-test.sh LABEL [FFMPEG]` — the live switch: ONE capture (video + audio,
  `-allow_format_change 1`, every frame logged by showinfo) through 3 switches.

`results/`: old-1 = driver before the change, new-1 = after, vr-new-3 = new driver +
VrecordQt6 build of 02:17. Live switch (08:12-08:19): live-1 = ffmpeg-ma with patch 0102
(`live-1-frames.txt`: frame number, stream time, size), vr-live-1 = VrecordQt6 with the
installed ffmpeg-ma (no option: the fallback, stream ends + restart), vr-live-3 =
VrecordQt6 with the patched ffmpeg-ma (0 restarts). Summary in docs/WINDOWS-DRIVER.md §8.
(`*.log` is git-ignored; these were added with `git add -f`.)
