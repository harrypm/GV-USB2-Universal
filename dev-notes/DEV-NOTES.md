# GV-USB2-Universal — dev notes

Updated: 2026-11-04 ("state functioning" restore point — NOT production ready).
Full session history: `logs/prompt-readme.md`.

## Current state (Linux)

- **STATE FUNCTIONING**: PAL capture pipeline runs end to end — user sees live
  colour bars at 720x576 @ 25 fps on the native V4L2 device (/dev/video2, reports
  PAL/UYVY/720x576) and via the userspace lib. Colour verified against source.
- **NOT production ready**: PAL wire delivers 480.7 of 576 lines/frame (kernel
  path tail rows are all-zero = GREEN bar; userspace path pre-fills broadcast
  black = black bar). Full 576-line delivery unresolved tonight.
- Native kernel driver (reference clone, patched): default standard PAL_B,
  mask-based resolution (any 625/50 = 720x576), stream-start crop = proven
  sequence (13/f4/12/d2 + 07&=0x0f), isoc debug counters (urbs/pkts/data/status/
  frames/ovf/bytes) with per-frame dmesg print + 100-URB heartbeat.
- Kernel iso path intermittently delivers ZERO URB completions (seen all evening
  after the 15:16 boot's userspace/kernel interleaving; cold-boot kernel capture
  streams at 480 lines). Userspace on identical device state streams perfectly.
  Root cause NOT identified — needs usbmon-level capture next.
- DEVICE WEDGE PATTERN (user session lockups): the probe's 750-register dump
  wedges the bridge control path (reads fail -110 from reg ~0x048f up) when the
  device has been iso-streaming recently. Two occurrences (22:18, 23:09).
  Recovery: physical power cycle; `gvusb2-kattach --reset` revived it once.
  RULE: kill consumers by PID, reset via kattach, THEN reload the module.
- New tools: `gvusb2-line-test` (PAL-only live register phases + lines/frame +
  PNG snapshots), `gvusb2-kattach` (hand device back to kernel driver / port
  reset, no root).
- Userspace lib: `GVUSB2_AUDIO_ALT=1` hook replicates the kernel sound driver's
  interface-2 altsetting select — A/B tested, NO effect on line delivery.
- SDT register 0x1c bit7 (0x97 in kernel sessions) is READ-ONLY status, not a
  control (write-tested).

## Verified findings (hard data)

- Wire format is **UYVY** (chroma at even byte offsets, luma at odd). Kernel driver's
  label was right; earlier "YUYV" verdict (from dead-chroma free-run data) was wrong —
  with live chroma the variance test flips. All tools now default UYVY.
- Chroma death root cause: register *timing*. The kernel streams seconds after probe;
  by then the TW9910 has locked (STATUS1 bit0 HLOCK) and clamps the crop constants
  itself (13->12, f4->f0, 12->0a, d2->d0). Writing crop regs pre-lock either sticks
  unclamped (480-line NTSC-geometry delivery) or breaks the window entirely (0 frames
  when writing the clamped values directly). Fix in our port: HLOCK poll + settle,
  then send the original kernel constants.
- Mux0 = composite (only live input; scan verified). Input select INFORM (0x02) mask 0x3c.
- Bridge reg 0x0103 (VBI) has no effect on delivered line count (swept 0x00-0x80).
- Audio-ADC init (GPIO 0x30 + I2S enable) is NOT the line-count or chroma cause
  (kernel oracle runs without it — its ALSA bind fails -16 — and still gets 576 lines).
- Host constraint: SWIOTLB caps single usbfs URB DMA mapping at 256 KB → default
  16 transfers x 64 iso packets (192 KB/URB). Upstream kernel 4x256 (768 KB) URBs
  fail submission on this host ("swiotlb buffer is full").

## Known issues / gotchas

- **480 of 576 PAL lines delivered** in our pipeline (240/field); kernel delivers 576
  (288/field, VBI-inclusive). INVESTIGATED TO EXHAUSTION 2026-11-03: crop override
  removal, kernel-clamped values, settle time, SDT sweep, bridge 0x0103 sweep,
  audio-init removal, warm-chip, init reorder, 8.3 MB in-flight buffering — all
  eliminated. Full TW9910 + bridge register dumps are IDENTICAL between sessions;
  wire rate differs (17.3 vs 20.7 MB/s) — the device itself truncates per-field
  lines based on an UNREADABLE/write-only harvest-window state. The kernel's extra
  rows contain VBI-ish near-black lines -> the missing 96 lines belong to the VBI
  pin-mode family (user: 720x608 PAL / 720x512 NTSC) — queued with the post-audio
  VBI work. Interim: PAL stays 576 with broadcast-black tail; NTSC (480) complete.
- v4l2loopback 5.15.216 + exclusive_caps=1 wedges (advertises neither capture nor
  output caps) on abnormal session ends. Fixed by module reload; exclusive_caps now
  dropped from all scripts. Teardown discipline: consumers close BEFORE the producer.
- The tune console (gvusb2-tune) cannot exit on SIGINT while blocked in fgets
  (stdin pipe held open) — kill the feeder process for EOF exit.
- Isaac-Lozano upstream bugs patched in our reference clone: unbounded I2C busy-wait
  (kernel wedge — reboot required), 4x256 URB geometry (SWIOTLB failure).

## Next steps (user-directed order)

1. **PAL/NTSC resolution output** — honest per-standard output now (NTSC 720x480
   complete; PAL 720x576 with black tail); full 576-line PAL delivery investigation
   continues alongside audio work.
2. **Audio capture** (interface 2, altsetting 1, isoc ep 0x84, 256 B packets, raw
   S16LE 48k stereo; ADC init: bridge 0x0002/0x0000 GPIO 0x30 + 0x0500=0x00 +
   0x050c=0x01) — then VBI pin mode (user: hardware supports 720x608 PAL /
   720x512 NTSC with VBI) — bridge reg beyond 0x0103, TBD.
3. Windows port (WinUSB + softcam DirectShow), macOS port (CMIO extension).
4. Optional: no-signal slate for gvusb2-webcam; OBS control surface (v4l2loopback
   exposes no V4L2 controls — CLI flags only; Windows softcam emulates controls).

## File map

- `src/libgvusb2/` — core (reg.c/i2c.c/stk1150.c/tw9910.c/stream.c/core.c)
- `src/tools/` — capture, webcam, tune console, mux/sdt/chroma/vbi sweeps
- `reference/gvusb2-kernel/` — patched Isaac-Lozano clone (oracle; gitignored)
- `scripts/` — bringup (safe/oracle), loopback setup/reload, yuv_stats, luma_ascii
- `docs/` — PLAN.md, research, hardware protocol notes
- `logs/prompt-readme.md` — full session log
