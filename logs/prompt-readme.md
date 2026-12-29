# Prompt session log — GV-USB2-Universal kickoff

Date: 2026-11-01 (01:51 UTC start)
Host: Linux Mint, bash 5.1.16, `/home/user`
Repo created: `/home/user/GV-USB2-Universal`

This file records the full session per the user's standing rules: all inputs,
commands run, outputs, sources, and decisions, so nothing relies on conversation
context that may be summarized away later.

## User prompt (verbatim)

> GV-USB2-Universal, a cross plaform replacembnt Windows/MacOS/Linux Driveer for
> the GV-USB2 grabber, (8-bt 4:2:2 YUV) I want to make this show as a normal
> webcam, find exsiting drivers, make a local plan and repo for the project.

Attached user command (pre-prompt): `cd '..'` — status finished, exit code unknown;
output read via tool: empty (no output captured).

User rules applied this session: verify against hard data before claiming accuracy;
no premature "done/working" summaries; session readme (this file); features must be
fully implemented, not just look implemented; FFprobe/MediaInfo before assuming
media-file properties (reflected in PLAN.md acceptance criteria).

## Commands run (agent)

1. Read output of user's `cd '..'` command (id `precmd-8101280680418197760-1`)
   → empty result, nothing to act on.
2. `uname -r; lsusb; ls -1 /home/user; find /lib/modules/$(uname -r) -name '*gvusb2*';
   modinfo -n gvusb2; modinfo -n v4l2loopback; ls /dev/video*; v4l2-ctl --list-devices`
   (read-only). Key outputs:
   - Kernel: `5.15.0-198-generic`
   - GV-USB2 attached: `04bb:0532 I-O DATA GV-USB2` (lsusb)
   - `modinfo: ERROR: Module gvusb2 not found.` (no kernel driver installed)
   - v4l2loopback available: `/lib/modules/5.15.0-198-generic/kernel/v4l2loopback/v4l2loopback.ko`
   - `/dev/video0`, `/dev/video1` exist, both belong to a Hagibis device
     (different grabber — loopback must use a free index)
   - `/home/user/GV-USB2-Universal` did not exist (name free)
3. `git init` in the new repo (see below).

## Web research performed (queries)

- gvusb2 Linux kernel staging driver I-O DATA GV-USB2 mainline
- I-O DATA GV-USB2 Windows open source driver replacement libusb reverse engineering
- I-O DATA GV-USB2 macOS driver capture support
- nusb rust usb library isochronous transfer support cross platform
- macOS virtual camera CoreMediaIO camera extension open source example
- Windows 11 Media Foundation virtual camera MFCreateVirtualCamera

## Pages fetched / examined

- Isaac-Lozano/GV-USB2-Driver: README, Makefile, `gvusb2.h`, `gvusb2-regs.h`,
  `gvusb2-core.c`, `gvusb2-vid.c`, `gvusb2-v4l2.c` (via search snippet),
  `gvusb2-i2c.c`, `gvusb2-snd.c`; issues #8 (macOS demand), #14 (kernel 7 build
  break, fixed by PR #13)
- tshino/softcam README (DirectShow virtual camera, MIT)
- Rust kernel RFC thread (Colin Braun, July 2026) — audio-only driver, STK1150
  notes, audio interface 2 / altsetting 1 / endpoint 4
- NixOS/nixpkgs#109560 (real dmesg of the device: altsetting 5, endpoint map,
  VID/PID, serial)
- linux-hardware.org 04bb:0532 page (no driver in any kernel ≤ 7.1)
- libusb Windows wiki (WinUSB/libusbK/usbdk backends, isochronous support notes)
- nusb docs + issue #47 (no isochronous support yet) + releases
- Microsoft Learn MFCreateVirtualCamera; microsoft/Windows-Camera VirtualCamera
  sample; smourier/VCamSample
- macOS: lvsti/CoreMediaIO-DAL-Example (DAL deprecated → Camera Extensions),
  ldenoue/cameraextension, daily-co/daily-virtual-camera, dautovri/SimulatorCamera,
  webcamoid/akvirtualcamera
- I-O DATA official pages (product/spec — Windows-only support, NTSC spec)
- Community Windows guides: iotku gvusb2-guide, aaproductions.net gvusb2 page,
  VideoHelp thread 410705 (driver versions/quirks/mirrors), sukegames blog (HVCI),
  oldskool.org FTP driver archive listing

## Key findings

1. No mainline Linux kernel driver exists for 04bb:0532 (any kernel ≤ 7.1); only
   the 2019 Isaac-Lozano out-of-tree kernel driver (V4L2 + ALSA, dual BSD/GPL).
2. Windows: official I-O DATA WDM/DirectShow driver only; serial-gated Japanese
   installer; HVCI conflicts, audio screech, fps-preset bugs documented by users.
   No open-source replacement.
3. macOS: nothing exists; community demand open since 2021.
4. Complete device protocol extracted from Isaac-Lozano source (see
   docs/hardware/usb-protocol-notes.md): control-transfer register access, STK1150
   init table, I2C-over-USB block, TW9910 map, video ep `0x82` @ interface 0
   altsetting 5 (3072 B high-bandwidth iso), audio ep `0x84` @ interface 2
   altsetting 1, packet framing, 4×256-packet URB geometry.
5. Transport decision: libusb-1.0 (iso on all 3 OSes); nusb rejected (no iso yet).
6. Webcam plumbing: v4l2loopback (Linux, already installed on host), softcam
   (Windows DirectShow, MIT) + MFCreateVirtualCamera (Win11 22000+, later), CMIO
   Camera Extension (macOS 12.3+, distribution needs Apple Developer Program).

## Decisions made

- Architecture: userspace C11 core (`libgvusb2`) on libusb-1.0 with per-OS sinks
  (v4l2loopback / softcam DirectShow / CMIO extension); no kernel drivers.
- Phased plan: Phase 1 Linux bring-up (kernel driver as reference oracle), Phase 2
  Linux webcam, Phase 3 Windows, Phase 4 macOS, Phase 5 polish/packaging.
- Audio deferred past v1 (protocol documented for later).
- Proposed license: dual BSD-3-Clause OR GPL-2.0-only (mirrors Isaac-Lozano) —
  pending user confirmation.
- Repo laid out docs-first; no commits made (user did not request commits).

## Files created this session

- `README.md` — project overview, device facts, architecture, roadmap, status
- `docs/PLAN.md` — full phased plan with acceptance criteria and risks
- `docs/research/existing-drivers.md` — all existing options, links, quirks
- `docs/hardware/usb-protocol-notes.md` — source-verified device protocol
- `prompt-readme.md` — this log
- `LICENSE` — dual BSD-3/GPL-2 notice + full BSD-3 text
- `.gitignore`
- `git init` run; working tree left with untracked files (no commit requested)

## Commands run (full list, in order)

1. (tool) read_executed_shell_command_output `precmd-8101280680418197760-1` → empty
2. (tool) web_search x3 (existing drivers: Linux mainline/RFC, Windows, macOS)
3. (shell) uname/lsusb/module/v4l2 checks (read-only) — outputs above
4. (tool) fetch Isaac-Lozano README/Makefile/core + softcam README;
   web_search x3 (nusb iso, macOS CMIO, Windows MF virtual camera)
5. (tool) fetch Isaac-Lozano vid/i2c/regs/h/snd sources
6. (tool) create_plan (conversation plan, id `16c36464-5f4b-4e48-bf56-2f31e61f0a79`)
7. (tool) create_file x7 (repo docs above)
8. (shell) `git --no-pager -C /home/user/GV-USB2-Universal init` + status

## Open questions handed to the user

- Audio in scope for v1 or deferred (plan assumes deferred)?
- OS priority after Linux (Windows or macOS next)?
- PAL or NTSC primary; which real signal source for validation?
- Raw interlaced vs deinterlaced output at the webcam sink?
- License confirmation (dual BSD-3/GPL-2)?
- Windows / macOS test hardware available for Phases 3–4?

---

# Session 2 — 2026-11-02: Linux implementation (Phases 1 + 2)

User prompt: "begin works on the Linux side"

Clarifying answers received: no analog signal source connected yet (user
will connect a test feed later); both composite and S-Video inputs
available. Remaining open questions (audio scope, OS order, license,
interlace default) still unanswered — defaults in use.

## Commands run + key outputs

1. Environment check (read-only): passwordless sudo NOT available
   ("sudo: a password is required"); kernel headers present
   (/usr/src/linux-headers-5.15.0-198-generic); libusb-1.0 1.0.25 dev
   installed; gcc/make/git/ffmpeg/ffprobe/ffplay/v4l2-ctl/python3 present;
   user in plugdev, video, sudo groups; GV-USB2 on bus 003 device 003 with
   usbfs node root:root 0664 (user-inaccessible until the udev rule);
   blackmagic_io and uvcvideo loaded (other capture devices); no gvusb2
   kernel module present.
2. `git clone --depth 1` Isaac-Lozano/GV-USB2-Driver ->
   reference/gvusb2-kernel
3. `curl` mainline drivers/media/i2c/tw9910.c ->
   reference/tw9910_mainline.c (1019 lines); read full gvusb2-v4l2.c,
   gvusb2-vid.c, gvusb2-vid.h from the clone.
4. `lsusb -v -d 04bb:0532` -> real descriptor map VERIFIED: interface 0
   altsettings 0-5 with isoc IN 0x82 (altsetting 5 wMaxPacketSize 0x1400);
   interface 2 altsettings 0-1 with isoc IN 0x84 (altsetting 1
   wMaxPacketSize 0x0100). Exactly as documented.
5. Wrote the implementation (see files below); `make` -> one compile
   error (libusb iso descriptors have no `offset` member, unlike kernel
   URBs) -> fixed by computing the fixed 3072-byte stride -> clean build,
   zero warnings, gvusb2-capture + gvusb2-webcam linked.
6. Reference kernel modules: first build failed (upstream Makefile uses
   `$(PWD)` which pointed at /home/user) -> fixed invocation in our
   Makefile and scripts -> `gvusb2-sound.ko` + `gvusb2-video.ko` built
   against 5.15.0-198 (one harmless upstream warning about the `index`
   global; BTF skipped, normal for out-of-tree).

## New protocol facts extracted this session

- TW9910 "phase6" init table (from gvusb2-v4l2.c):
  0x06=0x00, 0x03=0xa2, 0x05=0x01, 0x19=0xde, 0x1a=0x0f, 0x1b=0x00,
  0x6e=0x28, 0x06=0x80 (SRESET)
- Procamp defaults written by the kernel driver at probe:
  0x10=0x80, 0x11=0x80, 0x13=0x80, 0x14=0x80, 0x15=0x00, 0x12=0x50
- Bridge: reg 0x05f0 |= 0x08 ("always double word"); crop defaults
  0x0110-0x0117 from the custom V4L2 controls (V start 2, H start 4)
- Mainline tw9910_s_std(): VVBI(0x55) bit 0x10 per standard;
  CROP_HI/VDELAY/VACTIVE — NTSC vact 240 vdelay 18, PAL 288/24,
  hact 720 hdelay 15
- Mainline tw9910_s_stream(1): OPFORM low 3 bits = 0, ACNTL1/ACNTL2
  power-up; s_stream(0): tri-state (rev 0 -> 0x06, rev 1 -> 0x07) +
  power-down; revision read from ID reg 0x00 (expected ID nibble 0x0b)
- Kernel driver labels its pixel format UYVY while the Windows world
  uses YUY2 — true wire byte order UNVERIFIED; scripts/yuv_stats.py
  auto-detects it (luma-variance at even vs odd byte offsets)

## Files created this session

- src/libgvusb2/{gvusb2.h, internal.h, core.c, reg.c, i2c.c, stk1150.c,
  tw9910.c, stream.c}
- src/tools/{gvusb2-capture.c, gvusb2-webcam.c}
- Makefile, packaging/udev/99-gvusb2.rules,
  scripts/{setup-loopback.sh, linux-bringup.sh, yuv_stats.py}
- .gitignore updated (reference/ ignored)

## Fixes applied over upstream

- Upstream I2C busy-wait infinite-loop bug -> bounded poll (100 tries,
  200 us apart)
- libusb iso packet buffer position -> fixed-stride computation
- Upstream kernel Makefile $(PWD) assumption -> handled in our Makefile
  and scripts

## Pending (blocked on root access / user action)

- User to run: `sudo bash scripts/linux-bringup.sh` (installs udev rule
  + re-triggers, loads reference kernel modules, captures 250 PAL frames
  oracle, unloads modules, creates v4l2loopback /dev/video9)
- Then (as user): ./gvusb2-capture --pal --frames 250 -o
  captures/userspace_pal.yuv; compare with yuv_stats.py + ffprobe;
  gvusb2-webcam + ffplay /dev/video9 round-trip
- Real-signal validation once a test feed is connected

## Incident 2026-11-02/03: kernel-driver wedge (reboot required)

User ran `sudo bash scripts/linux-bringup.sh`; the session locked up and
had to be killed twice (one of my diagnostic commands was also killed
mid-run).

Hard data (procfs probes, 2026-11-03):

- `/proc/modules`: `gvusb2_video ... -1 - Unloading` — stuck mid-unload;
  `gvusb2_sound` still Live; in-tree `tw9910` auto-loaded alongside
- D-state processes: `rmmod gvusb2-video gvusb2-sound` (pid 1610725,
  never returned — this is what locked the session) and an `lsusb`
  (blocked reading the wedged device's uevent — explains my killed
  diagnostic)
- No v4l2-ctl / bring-up processes remained; load average sustained ~5.8
- Script artifacts show exactly how far it got: udev rule installed OK;
  both modules insmodded OK (dmesg log written: "found video at altsetting
  5 endpoint 1", tw9910 "Product ID b:0"; audio probe failed harmlessly
  with -16 — no free ALSA index, snd_usb_audio/blackmagic hold them);
  /dev/video0 created as "gvusb2"; `ref_kernel_pal.yuv` created but
  **0 bytes** — the hang was `v4l2-ctl --stream-*` waiting forever for
  the first completed frame (no input signal connected → the device
  delivers no complete frames), and the subsequent `rmmod` then hung in
  the driver's unload path, pinning the module in Unloading state
  forever

Root cause: upstream kernel driver defects (unbounded I2C busy-wait +
unload path that can block indefinitely). A module stuck in "Unloading"
state cannot be removed — reboot is the only clean recovery. Additional
lesson: with no input signal the device produces no complete frames at
all (proven by the 0-byte oracle capture), so all real-video validation
requires the signal source.

Fixes applied 2026-11-03:

- reference clone patched: `gvusb2-i2c.c` busy-wait bounded
  (attempts++ + usleep_range) — the same fix our userspace port already
  had; reference modules rebuilt with the patch
- `scripts/linux-bringup.sh` rewritten: default mode is now SAFE (udev
  rule + v4l2loopback only — no kernel driver, cannot hang); the
  kernel-driver oracle is opt-in via `--oracle`, runs the capture under
  `timeout -k 10 -s INT 90`, refuses to start if gvusb2 modules are
  already loaded, tolerates the harmless ALSA -EBUSY, and verifies a
  clean unload
- oracle capture fixed to pixelformat=UYVY (the kernel driver's actual
  format label)

Recovery: user reboots the machine. The udev rule, repo, and captures
persist across reboot.

---

# Session 3 — 2026-11-03: userspace capture validated (free-run)

User rebooted (wedge cleared; verified via /proc/modules). User confirmed
only the terminal had locked up (contained wedge). The udev rule was
applied at boot — /dev/bus/usb/003/003 is root:plugdev, so all userspace
testing below ran as the normal user, no sudo.

## Events and hard results

1. First run failed on a CLI bug of mine: --pal/--ntsc were documented in
   examples/scripts but not implemented — added as shorthand flags to
   both tools, rebuilt.
2. Setup path fully SUCCEEDED on hardware (open/claim/altsetting 5,
   STK1150 init, TW9910 init incl. ID read + silicon revision), but iso
   submission failed: LIBUSB_ERROR_IO. Output to captures/ also hit
   "Permission denied" (dir was root-owned from the sudo script) —
   worked around by writing to the repo root; linux-bringup.sh now
   chowns captures/ to SUDO_USER.
3. Kernel log diagnosis: "xhci_hcd 0000:07:00.0: swiotlb buffer is full
   (sz: 393216 bytes)" + "usbfs: usb_submit_urb returned -11" — this
   host's USB DMA is bounced through SWIOTLB (256 KB max contiguous
   mapping), so the kernel-driver geometry (4 x 256 packets = 768 KB per
   URB) can never submit over usbfs. This also explains the 0-byte
   kernel oracle on 2026-11-02 and refutes the "no signal = no frames"
   theory. /proc/cmdline has no iommu/swiotlb params — swiotlb is
   platform-active on this host.
4. Fix: default URB geometry 16 transfers x 64 packets (192 KB/URB,
   same 3 MB in flight), env-tunable (GVUSB2_TRANSFERS,
   GVUSB2_ISO_PACKETS), GVUSB2_DEBUG prints discovered interfaces and
   geometry.
5. RESULT (20 s, PAL, composite, no signal): 500 frames at exactly
   25 fps, every frame 829440 bytes, desyncs=0 overflows=0 iso_err=0
   urb_err=0, clean exit. ffprobe: 20.00 s, 165888 kb/s, 25 tbr.
6. scripts/yuv_stats.py had a string-concatenation SyntaxError — fixed.
   Verdict: byte order is **YUYV** (luma at even offsets, std 47.7 vs
   0.4); Windows YUY2 label correct, kernel driver's UYVY is a
   mislabel. gvusb2-webcam default fourcc flipped to yuyv.
7. Free-run content analysis (new scripts/luma_ascii.py — terminal
   luma rendering; ffmpeg PNG extraction returned empty via the image
   tool so visualization stayed numeric): every frame identical, Y in
   {0,128} only, uniform across columns, ~480 of 576 lines delivered
   (gray fill + zero tail; (480/576)*128 = 106.67 = measured mean),
   chroma stuck ~0 (no colour burst).
8. Fixed gvusb2-capture stats-interval printing glitch (multiple lines
   per interval).

## New open question for the real-signal test

- The kernel driver's fixed stream-start crop override (VACTIVE 0xf4 =
  244 lines/field, ~488/frame) may truncate real PAL 576-line video —
  compare against the source and, if needed, make the crop
  standard-dependent (mainline tw9910 s_std: vact 240/288).

## Loopback webcam validation (2026-11-03, same session — COMPLETE)

User ran the safe bring-up script (sudo; clean output): udev rule
re-installed, /dev/video9 created — v4l2-ctl lists it as "GV-USB2
(platform:v4l2loopback-000)". FUTO Notes confirmed at
/home/user/Documents/futo-notes/.

Round-trip test, all as normal user:

- producer: ./gvusb2-webcam --pal --seconds 15 (announces YUYV
  720x576 to consumers)
- consumer: ffmpeg -f v4l2 on /dev/video9, 250 frames requested
- RESULT: producer wrote 362/362 frames, 0 dropped, desyncs=0
  iso_err=0 urb_err=0, exit 0; consumer captured exactly 250 frames
  (207,360,000 bytes = 250 x 829,440, 0 remainder)
- Round-tripped content IDENTICAL to the direct capture: yuv_stats
  Y mean=106.7 std=47.7, chroma 0.8, verdict YUYV; ffprobe: 10.00 s,
  165888 kb/s, 25 tbr, fourcc YUY2
- The GV-USB2 now appears as a normal webcam ("GV-USB2") to any V4L2
  application, with zero measurable degradation through the loopback.

## FUTO Notes copy (per standing rule)

- /home/user/Documents/futo-notes/GV-USB2-Universal/GV-USB2-Universal Notes.md
  (project quick-ref)
- /home/user/Documents/futo-notes/GV-USB2-Universal/prompt-log.md
  (copy of this file, refreshed at end of session)

## Visual confirmation (user report, 2026-11-03)

- ffplay test: window displayed on the user's screen for 12 s; ffplay
  negotiated YUY2/yuyv422 720x576 25 fps from /dev/video9 (one harmless
  note: "driver does not permit changing the time per frame" — v4l2-
  loopback rejects consumer-side S_PARM; the producer had already set
  25 fps); producer wrote 487 frames, 0 dropped; timeout exit 124 as
  designed.
- USER REPORT: "video feed works but ffplay just shows green".
- Explanation, matching the numeric capture data exactly: the free-run
  pattern is Y=128 with chroma clamped to ~0. YCbCr->RGB of
  (Y=128, U=V=0) = (0,255,0) pure green; the undelivered line tail
  (Y=0) renders black. Verified by converting the actual captured
  frame. NOT a byte-order or pipeline bug — it is the TW9910's
  no-signal output (no colour burst -> colour killer mutes chroma to
  0 instead of neutral 128; the Windows stack substitutes a blue
  screen, the raw chip does not).
- With a real signal: chroma centres near 128 and colours should be
  natural (byte order already verified YUYV).
- Possible Phase-5 enhancement: no-signal detection in gvusb2-webcam
  (TW9910 STATUS registers — VLOCK/VLOSS bits to be verified
  empirically once a signal is attached) substituting a slate frame
  so the webcam shows something friendly when idle.

## Loopback wedge incident (2026-11-03 ~02:21)

- User connected a PAL source via CVBS and asked for a live feed.
  Relaunch failed: gvusb2-webcam got VIDIOC_S_FMT EINVAL and ffplay
  "Not a video capture device" — v4l2-ctl --all showed the loopback
  advertising NEITHER capture nor output caps (0x05200000 only).
- Cause: the earlier 12 s visual test terminated ffplay with SIGINT
  mid-stream (timeout -s INT); v4l2loopback 5.15.216 + exclusive_caps=1
  wedges on abnormal consumer termination. Producer args/order were
  identical to the two earlier successful runs — confirmed state, not
  code, regression.
- Fix: module reload (root) — added scripts/reload-loopback.sh.
  Operational lesson: never SIGINT/SIGKILL consumers of this module
  mid-stream; let them exit cleanly (window close / q / --seconds).

## Real-signal findings (2026-11-03 ~02:25, PAL CVBS connected)

- Live feed relaunched after the loopback reload: producer streaming,
  ffplay window live; OBS Studio also enumerates "GV-USB2" (user
  confirmed). User report: feed "very wrong" vs the expected standard
  YUYV webcam behaviour.
- Hard data from the live capture (captures/pal_cvbs_live.yuv, 100
  frames):
  - luma carries real picture content (structure, objects, Y 0..218)
  - CHROMA IS DEAD: every chroma byte ~0x01 (hex dump of a scanline:
    85 01 7e 01 84 01 7f 01 ...); U and V statistically identical
    (mean |U-V| = 1.7)
  - luma has a perfect period-2 ripple (self-diff shift2=0.8 vs
    shift1=9.2) = undemodulated PAL subcarrier sampled at 2x fsc ->
    fine vertical stripes
  - delivered lines: 480 of 576 WITH a real PAL signal -> VACTIVE
    0xf4 crop truncation CONFIRMED
  => the capture is effectively monochrome + subcarrier stripes; the
     visible wrongness = that + interlace combing + square-pixel
     aspect. A second ffplay window with yadif + 4:3 scale was opened
     for correct viewing.
- OBS controls note: v4l2loopback exposes no V4L2 controls (module
  limitation); procamp is CLI-only today; the Windows softcam sink
  emulates controls natively — Linux control exposure is a roadmap
  item.
- Suspects for dead chroma: colour killer not unlocking (PAL burst
  not demodulating) — SDT (standard selection reg 0x1c, the
  commented-out {0x1c,0x0f} in phase6), saturation defaults, or the
  chroma demod simply never being programmed (mainline tw9910_s_std
  only writes crop regs; the chip is supposed to auto-detect).
- Decisive A/B prepared: reference kernel driver patched for this
  host (16x64-packet URBs + bounded I2C busy-wait), rebuilt; oracle
  script now stops our userspace tools before insmod. Awaiting:
  sudo bash scripts/linux-bringup.sh --oracle
  Interpretation: kernel capture WITH colour -> our port has a bug
  (diff register sequences); WITHOUT colour -> the inherited register
  config is chroma-broken on real signals and we diverge from it
  (SDT / colour-killer / saturation experiments via our I2C path).

## PAL line-count investigation (2026-11-03 03:10-06:30, COMPLETE)

Goal: full 576-line PAL delivery (kernel oracle delivers all 576 rows
with real bar content; we delivered 480).

Elimination matrix — every candidate tested against the live bars:
- stream-start crop override (kernel's 0x13/f4/12/d2 + CROP_HI&=0x0f):
  REMOVED — it destroyed our correct set_std(PAL) window (24/288)
  and clipped delivery to 240 lines/field; without it the window regs
  are correct but delivery is STILL 240/field (rows 0-479 real)
- kernel-clamped values written directly (12/f0/0a/d0): ZERO frames
- settle time after HLOCK (700 ms): no effect on line count
- SDT sweep 0x00-0x0f (fixed per-window row metric): max 480 rows;
  chroma alive (~std 69) at several values; no value delivers 576
- bridge VBI reg 0x0103 sweep 0x00-0x80: no effect (all 480)
- audio-ADC init removed: no effect (still 480)
- warm-chip (back-to-back captures): no effect (both 480)
- init reorder (H/V-start bridge regs before phase6 SRESET, matching
  kernel probe order exactly): no effect (480)
- in-flight buffering 32x85 packets (8.3 MB vs 3 MB): no effect (480)
  -> host throttling/SWIOTLB latency ruled out

Full register diffs (both directions):
- TW9910 (0x00-0x6f, two points): only timing-state regs differ
  (STATUS1, crop clamping state, SDT 0x97 vs 0x17 mid-stream)
- STK1150 bridge (0x0000-0x05ff, 640 readable regs): IDENTICAL except
  a 0x0100 readback bit (b3 vs 33 — go-bit readback semantics)

Wire-rate finding: our session receives 17.3 MB/s payload (240
lines/field); kernel receives 20.7 MB/s (288/field). The DEVICE
decides the per-field line count — with identical readable register
state. Cause: an unreadable/write-only harvest-window configuration.

Key observation: the KERNEL's extra rows include near-black VBI-ish
lines (rows ~482-494) between active regions — its harvest window is
VBI-inclusive. The user has independently stated the hardware has a
VBI pin mode (720x608 PAL / 720x512 NTSC). CONCLUSION: the missing
96 lines belong to the VBI/harvest-window family — folded into the
post-audio VBI work per the user's own sequencing.

PAL final state for now: 480 real lines + broadcast-black tail,
correct colour (chroma U/V ~128-centered), 25 fps, zero errors.
NTSC: 720x480 complete.

## Remaining

- Full 576-line PAL delivery: blocked on the VBI/harvest-window
  investigation (with the audio milestone, per user sequencing)
- Audio capture next, then VBI (720x608/512)
- Interlace field order + 10-min soak still to do
- Windows (Phase 3), macOS (Phase 4)
- Kernel-driver A/B oracle (opt-in --oracle, timeout-guarded, patched
  reference driver) — only with a signal connected
- Audio (deferred past v1), Windows Phase 3, macOS Phase 4
- Optional: no-signal slate for gvusb2-webcam (see above)

## Session — 2026-11-03 16:31Z — feed restart after reboot
- Found: kernel driver (gvusb2_video/gvusb2_sound) re-bound after reboot; stale 6-min-old userspace pipeline (PIDs 82806-82808) fighting it for the device — feed dead.
- Killed stale pipeline; library self-detaches kernel video driver at open (core.c:165-178), no root needed.
- Relaunched detached: `./gvusb2-capture --pal --input composite - | DISPLAY=:0 ffplay -hide_banner -fflags nobuffer -f rawvideo -pixel_format uyvy422 -video_size 720x576 -framerate 25 -vf yadif,scale=768:576 -` (log: /tmp/gvusb2-feed.log)
- Verified from log: 720x576 @ 25 fps, frames incrementing, desyncs=0 overflows=0 iso_err=0 urb_err=0. User visual confirmation pending.

## Session — 2026-11-03/04 (evening) — kernel-path zero-frames investigation
Hard facts established:
1. PAL mode profile is now correct in the native driver: default standard PAL_B,
   mask-based resolution (any 625/50 variant = 720x576 UYVY, sizeimage 829440),
   stream-start crop = the proven sequence (07&=0x0f, 08=13, 09=f4, 0a=12, 0b=d2).
   v4l2-ctl confirms "PAL, 720/576, UYVY" on /dev/video2.
2. Userspace lib on the same device: 720x576 @ 25 fps, zero errors, streamed for
   hours (279-frame proof capture after the 22:24 reset). Wire = 480.7 lines/frame.
3. Kernel iso path: URBs submit cleanly (16x64 SWIOTLB patch confirmed present in
   gvusb2.h — earlier "patch lost" claim was WRONG), altsetting 5 verified via
   sysfs, yet ZERO URB completions, zero counters, zero bytes in every attempt
   tonight. Instrumented driver (dbg counters: urbs/pkts/data/status/frames/ovf,
   heartbeat every 100 URBs) built 17:40 — counters never printed.
4. SDT 0x1c bit7 (0x97) is READ-ONLY status — write-tested, does not stick,
   delivery unchanged. Not a control.
5. DEVICE WEDGE PATTERN: every module (re)probe's 750-register dump after the
   device has been iso-streaming wedges the bridge control path (reads -110 from
   reg ~0x048f up; processes then hang in D-state ioctls = session lockups).
   Happened 22:18 and 23:09. Cold-boot probe (15:19) and kattach-reset probe
   (22:24) were clean. libusb_reset_device (kattach --reset) revived the device
   at 22:24; userspace then streamed perfectly.
6. The 23:09 wedge occurred with NO userspace session active — not an
   "insmod while streaming" issue. The probe dump itself is the trigger.
Pending: physical power-cycle (unplug/replug) of the stick, then instrumented
kernel capture + counters, then userspace A/B — all detached, no pattern kills
(PID-tracked only). Files: tools/gvusb2-line-test.c (PAL-only live experiment
runner), tools/gvusb2-kattach.c (driver re-attach / port reset), driver counters
in reference/gvusb2-kernel (gvusb2-vid.{c,h}).

## Session — 2026-12-02 — cleanup + improvements pass
Prompts: "cleanup and improve GV-USB2 universal"; "cleanup, commit, update notes".
- libgvusb2: libusb->GVUSB2_ERR mapping in open(); per-transfer stats batching
  (was 3 mutex ops per iso packet); transient URB failures resubmitted instead
  of retired; cached GVUSB2_DEBUG; apply_standard() dedupes frame-buffer alloc;
  bridge crop writes as a table; dead `#if 0` audio-ADC block replaced by note.
- Tools: gvusb2-webcam deduplicated onto webcam-shared.h (sink_route/sink_open/
  sink_close shared with gvusb2-webcam-kernel). Fixed: -s/--pal/--ntsc ignored;
  --sink loopback overridden by akvcam autodetect; spurious akvcam format
  warning; munmap(len 0) leaks; RGB24 now BT.601 limited range (integer).
  webcam-kernel: poll() instead of 1 ms sleep loop.
- Build: pattern-rule Makefile with -MMD deps; /gvusb2-* ignored; tracked
  gvusb2-webcam-kernel binary removed from git. Clean under -Wconversion etc.
- Verification: `./gvusb2-capture --pal -t 6` -> 143 frames, 25 fps,
  desyncs/overflows/iso_err/urb_err all 0. A/B vs HEAD build (git worktree):
  149 frames, all 0, identical yuv_stats (input was black, Y~16 — picture
  content NOT verified). Webcam sinks not exercised (no modules loaded).
- Disk: removed ~2.15 GB of experiment .yuv dumps; kept pal_cvbs_live.yuv,
  ref_kernel_pal.yuv and all image/log evidence.

## Session — 2026-12-02 (cont.) — robustness: delivery thread, unplug, signal, rates, tests
Prompt: "1-4 and NTSC should be 29.97 / PAL 25 fps interlaced as 59.94i and 50i".
- Live STATUS1 read (PAL source): 0x01 right after setup, 0x69/0x79 once locked ->
  bit layout VDLOSS/HLOCK/SLOCK/FIELD/VLOCK/-/MONO/DET50. Our "HLOCK" poll had been
  testing DET50. Fixed to HLOCK+VLOCK with video present; settle kept.
- Library split: assemble.c / deliver.c / stream.c. New API: gvusb2_check_stream,
  gvusb2_get_signal, gvusb2_format (exact rational rates + 59.94i/50i labels),
  stats.cb_dropped, GVUSB2_ERR_DISCONNECTED.
- Tests: `make check` (2 suites); mutation-verified (broken interlace step and
  broken drop counter both caught); ASan/UBSan + TSan clean.
- Hardware: PAL 6 s capture 0 errors, picture stats identical; A/B vs HEAD 4 s:
  99 vs 99 frames (startup +0.2 s for real lock wait). --ntsc on PAL source warns
  "source looks like 50 Hz (PAL)"; 0 frames — same on old build (pre-existing).
  Port reset mid-capture (gvusb2-kattach --reset): "GV-USB2 disconnected — stopping",
  rc=1, device OK after. TSan-instrumented live capture: no reports.
- Found: `make CFLAGS=...` dropped the Makefile's include flags (an earlier strict
  check in this session was invalid as a result) -> `override CFLAGS +=`.

## Session — 2026-12-02 (cont.) — "devices does not show up in obs" + auto-switch
- OBS: no v4l2loopback/akvcam loaded, no gvusb2-webcam running -> nothing to list.
- Direct capture: source had changed to NTSC (STATUS1 0x68, DET50 clear). PAL and
  NTSC both 0 frames. Original build (6c18588) and 3284b2a also 0 -> pre-existing.
- Live experiment: NTSC + kernel stream-start crop constants -> 30 frames/s,
  60 status/s, 20.7 MB/s, 691200 B/frame. Fix applied per standard (NTSC only).
  PNG of frame 60: 100% colour bars, correct order/colours.
- User: "there should be some auto-switch logic" -> gvusb2_detect_standard(),
  --standard auto default in capture/webcam, webcam mid-stream switch + re-route.
  Auto capture on NTSC source: detected NTSC, 97 frames, 0 errors.
- GVUSB2_DEBUG bridge dump hung >60 s mid-session (killed); device fine after.

## Session — 2026-12-02/03 — native V4L2 driver, PAL V-window fix, "no feed"
Prompts: "comtinue session"; "no feed input detected"; "no feed deteccted nor device
reload and test for me"; "reload and fix"; "live"; "try directlky"; "Not an hardware
thing reload the deriver"; "commit and fix".
- Earlier the same evening (prior session): new native driver src/linux/gvusb2.c
  (+ Kbuild/Makefile/dkms.conf, scripts/install-driver.sh); OBS used /dev/video2 and
  showed the 480-of-576 PAL problem. Fix attempt: bridge V end = 2 + vact (0x0122).
- Machine rebooted 22:48; module loaded by hand 22:57 -> every stream 0 frames, no
  errors. Userspace lib (same change) also 0 frames.
- V-end sweep (userspace, no signal, PAL, 3 s): 0xf2 238 lines/field 75 frames;
  0x100 252; 0x110 269; 0x120 285.8; 0x121 285.7 (74 frames); 0x122/0x123/0x130 ->
  0 frames, 1 status packet. V start 0..2 with end 0x120/0x121: 285.4-286.6 lines.
- Fix: cap V end at 0x0121 (BRIDGE_VEND_MAX) in driver and libgvusb2. Kernel capture
  via v4l2-ctl: 50/50 frames, 0 errors, all 576 rows carry data (were zero 480-575).
  Userspace: 62 frames/3 s, 0 errors. make check passes.
- Loading without sudo password: `pkexec /sbin/insmod ...` (desktop auth prompt).
- "No feed": TW9910 STATUS1 0x93 (VDLOSS) on composite and S-Video, PAL and NTSC,
  across module reload, USB port reset (kattach --reset) and a mux scan (all 8 INFORM
  settings flat, spread 2.8). Chip ID 0x58, ACNTL 0x06=0x00 (not powered down).
  TW register diff vs locked dump (captures/userspace_regs_v5.log): only status regs
  (01,1c,1e,30,31) and deliberate crop/OPFORM differ. 2-min live STATUS watch: no
  change. Earlier tonight the source was NTSC (0x68). User says it is not hardware;
  root cause of the missing signal NOT found.
- Driver enum_input reports non-current inputs as status 0 ("ok") — misleading in
  v4l2-ctl/OBS; only the current input's status is real.
- Final pass ("do a final quick pass, then reload" for Vrecord Qt6 testing): S_INPUT
  now marks the cached STATUS1 as VDLOSS and re-polls in 100 ms, so the new input
  never shows the old input's status. S_STD while streaming stays -EBUSY on a
  PAL<->NTSC change (apps restart the stream). Reloaded 00:32: 50/50 frames, 0 errors.

## Session — 2026-12-03 — ALSA audio in the native driver
Prompt: "continue GV-USB2 driver sessioin".
- Picked up uncommitted work (audio defines/struct only + field order -> INTERLACED_TB)
  and implemented audio in src/linux/gvusb2.c: video probe claims interface 2,
  ALSA card "GVUSB2", PCM open sets altsetting 1 + ADC init, close restores alt 0;
  managed vmalloc buffer; teardown from either interface's disconnect.
- Build clean. Reloaded via pkexec 00:51: "ready as video2 ... audio GVUSB2";
  lsusb -t shows If 2 Driver=gvusb2; PipeWire source appears.
- arecord hw:GVUSB2 5 s -> 960000 B; 20 s -> 20.03 s wall, 0 errors. Content: 1 kHz
  tone clipped at full scale (LE correct; byte-swapped is garbage).
- Audio + v4l2-ctl 150 frames concurrently: both 0 errors. Video signal VDLOSS
  (STATUS1 0x83) throughout — picture not checked.
- gvusb2-kattach --reset mid-recording: arecord read error "No such device", no
  WARN/BUG, re-probe with audio; PipeWire re-grabs the card (direct hw open then
  EBUSY — expected). parecord via PipeWire OK.
- Open: clipping cause (source level vs ADC/GPIO gain), userspace lib audio.

## Session — 2026-12-03 (cont.) — VrecordQt6 can't open/preview the GV-USB2
Prompts: "I still can not open it and preview it in QT6 vrecord"; "it is connected just
black audio feed yes"; "I also need OBS style device control in the UVC pannel".
- Found in ~/vrecord-qt6 (branch linux-self-contained, uncommitted):
  1. ffmpeg-ma (linuxbrew alsa-lib 1.2.15) could open NO ALSA device ("Unknown PCM",
     every card): system /etc/alsa/conf.d pulse hook fails with brew's plugin dir.
     Fix: main.cpp sets ALSA_PLUGIN_DIR to the system alsa-lib dir if unset.
  2. parseSources() dropped every entry: newer ffmpeg prints "/dev/video2 [GV-USB2] (none)".
     Regex now allows the trailing "(...)"; self-test case added (28/28 pass).
  3. New UvcControls widget in the UVC tab: V4L2 controls (sliders/checks/menus),
     Input, Standard, live signal status, Defaults; values saved per card name.
- The clipped 1 kHz audio = VrecordQt6's own DeckLink test generator (full-scale sine).
- Video still VDLOSS (STATUS1 0x83/0x93) — physical path to the GV-USB2 video input unknown.
- vrecord's saved UVC Scan was "bottom field first"; the driver delivers top field first.

## Session — 2026-12-03 (cont.) — "no video", clean unload in Vrecord
Prompts: "still no video signal but the rest looks okay"; "I have audio but no video";
"It is not a hardware issue"; "add clean unload/disconnect" ("I meant for Vrecord");
chain: "Composite via Decklink converter fed from the SDI 4k via Vecored test gen mode".
- Driver: sysfs /sys/bus/usb/devices/3-1.3:1.0/regs — read = bridge + all 256 TW9910
  regs; root write "br <reg> <val>" / "tw <reg> <val>" (hex). (ADV_DEBUG is off.)
- Live dump vs captures/userspace_bridge_v6.log (locked): ALL config regs identical
  (GPIO 5f/03/38, INFORM 40, crop, procamp, ACNTL); diffs only status regs 01/1c/1e/30/31,
  the intended V end, and audio regs 0501/0505.
- Live sweep with bars+tone on DeckLink (ffmpeg verbose: "Found Decklink mode 720 x 576
  with rate 25.00(i)" = SD PAL) and a capture running: INFORM 40-6c and 00-0c (all 4 Y
  pins, CVBS + S-Video), SDT 1c=07/00/01, bridge V end 0xf2, TW soft reset -> VDLOSS
  (STATUS1 0x83) every time. The decoder sees no sync on any analog pin.
- Same time, GV-USB2 audio carries the tone; at -6 dBFS generator level it still clips
  (-1.3 dBFS RMS): converter's pro (+4 dBu) analog audio into a consumer input.
- Open: converter analog output mode (component vs composite/S-Video) / which BNC feeds
  the GV-USB2. The only lock tonight was a different (NTSC) source.
- VrecordQt6 UvcControls: device opened per operation (never pins the driver); on
  ENODEV/unload shows "disconnected", polls, rebuilds + re-applies saved values on
  return. Verified: reload with panel open rc=0, "disconnected" then "device back".

## Session — 2026-12-03 (afternoon) — wrap-up: driver declared stable
Prompt: "finish work on GV-USB2 as its now stable".
- User confirms the GV-USB2 is stable. Not re-tested on hardware in this session
  (host rebooted ~13:37; stick not on the bus at the time).
- Driver: the regs/bridge debug sysfs files (added during the VDLOSS hunt) are now
  created only with module param debug_regs=1 (0444, default off), so a stock load
  exposes no raw register writer. Builds clean (no warnings); make check passes.
- README status, DEV-NOTES current state and the FUTO quick-ref now say STABLE.
- Committed driver + docs. VrecordQt6 GV-USB2 work (ALSA_PLUGIN_DIR fix, ffmpeg
  "(none)" source parsing, UvcControls panel with clean unload) committed in
  ~/vrecord-qt6 on linux-self-contained.

## Session — 2026-12-03 (afternoon, cont.) — Linux install guide + autosetup
Prompt: "update the docs and make a standard install guide for Linux and an autosetup script".
- scripts/setup-linux.sh: install (checks incl. in-use refusal, deps per package manager
  with headers for the RUNNING kernel, unload + blacklist old gvusb2_video/_sound,
  DKMS replace-install of all prior versions, modprobe with Secure Boot MOK steps on
  failure, verify report), --check (no root), --uninstall, --userspace (udev rule,
  plugdev, build tools), --no-deps, -y. Parses both dkms status formats.
- scripts/install-driver.sh -> wrapper around setup-linux.sh --no-deps (old CLI kept).
- packaging/udev rule: + TAG+="uaccess" (distros without plugdev).
- docs/INSTALL-LINUX.md: requirements, quick install, verify, OBS/ffmpeg/VrecordQt6
  usage, Secure Boot, manual per-distro steps, options, update/uninstall, troubleshooting.
- README: Install on Linux section; architecture/roadmap note native driver is the
  Linux path. DEV-NOTES updated.
- Verified: bash -n; --check / --help / non-root / bad-option paths; dkms-status parser
  on both formats; DKMS file set builds standalone (no warnings; usb alias present).
  NOT verified: root install run (needs sudo password); non-apt distros.

## Session — 2026-12-03 (afternoon, cont.) — technical docs
Prompts: "is there clear technical discription docs?"; "yes, and then load the driver
for tesing, its base capture app will be Vrecord QT6".
- New docs/LINUX-DRIVER.md, written from a full read of gvusb2.c: data-path diagram,
  source map, register access, init/standard/input/stream sequences, packet format and
  frame assembly, auto standard + signal status, V4L2 + ALSA interfaces, locking and
  lifetime, params/sysfs/log messages, build, known limits.
- usb-protocol-notes.md corrected (marked 2026-12-03): NTSC-only crop override + timing,
  bridge V window 0x0116/0x0117 (0x0121 ceiling), 16x64 URBs, INTERLACED_TB, audio
  1 ms / 192 B packets, open questions updated.
- PLAN.md marked historical for Linux. README + DEV-NOTES link the new doc.

## Session — 2026-12-03 (evening) — final inspection pass, push to GitHub
Prompts: "do a final inspection passs"; "We will save notes after and move onto windows
now, commit and push this to a private github repo".
- State found: stick plugged in (3-1.1), driver insmod-loaded = committed source, user
  had tested with VrecordQt6 AppImage (streams clean: desyncs/iso/urb errors all 0).
- Measured on the locked PAL source (v4l2-ctl, 40 frames): 287 lines/field both fields,
  rows 574-575 black; frames 0 and 5 one-field (start-up defect, documented, not fixed).
- Installer bugs found and fixed: (1) in-use check used the module refcount, which
  PulseAudio keeps at 1 via /dev/snd/controlC* whenever the stick is plugged in ->
  would always refuse; now checks real users (fds on the video node, PCM status).
  (2) `modprobe -r` cannot unload while the card is held, nor an insmod-loaded module
  ("Module gvusb2 not found") -> unbind via sysfs, wait refcnt 0, rmmod; rebind on
  failure. (3) deps step skipped when already satisfied; apt-get update failure no
  longer fatal. (4) old driver stays loaded until the new build succeeds. New
  `--reload` mode; `--check` prints the stable /dev/v4l/by-id name and capture users.
- Root test: `pkexec setup-linux.sh --reload` -> unloaded, loaded, re-probed as video0
  (was video2), dmesg clean.
- Docs: INSTALL-LINUX (reload instead of modprobe -r, stable device name, PAL 574 rows,
  start-up frames, new troubleshooting rows), LINUX-DRIVER (measured PAL lines, start-up
  defect + proposed fix, overflows meaning, unload mechanism, review findings),
  protocol notes (287 lines measured).
- Driver source NOT changed in this pass (pushed driver = tested driver).

## Session — 2026-12-03 (evening, cont.) — start-up one-field frames fixed
Prompt: "yes apply the fix".
- gvusb2.c status_packet: whole frames only (start at frame-end marker; deliver only
  when both fields stored data; else drop + reuse buffer, `partial` counter;
  RESYNC_MAX=8 status packets safety net). blank_buf() factored out; got[2], skipped.
- Baseline (old build) vs fixed build, same script (10 starts x 12 frames, locked PAL):
  5/120 incomplete (starts 1,2,4,6,9; frame 0/3/5) -> 0/120. Driver log: partial=1 in
  9 of 10 starts. Per-frame delta steady 40.0 ms. Long run 300 frames: 0 errors.
- Reloaded with `pkexec setup-linux.sh --reload` (user typed the password).
- Side finding while testing inputs: Composite "no signal" until the next stream after
  a capture on the dead S-Video input (2 of 3 tries) — documented, not fixed.
- Not tested: NTSC source with the new rule.

## Session — 2026-12-04 — NTSC test run
Prompt: "NTSC soruce deployed run though testing quickly".
- Source: NTSC colour bars + 1 kHz tone on Composite, auto-detected (720x480, 29.97).
  Driver = 371a8d6 build (insmod-loaded), not changed in this session.
- Whole-frame rule on NTSC: 10 starts x 12 frames YUYV + 10 x 12 UYVY -> 0/240
  incomplete (2 of the first 10 starts got EBUSY, 0 frames, in 0.01 s — the device was
  briefly held, VrecordQt6 was running; not a driver fault as far as seen).
- Frame content: no blank rows 0-479, bars correct in a PNG. Timing over 300 frames:
  mean 33.365 ms (min 31.13, max 40.48). 300 frames + 10 s audio together: 0 errors.
- Audio: 1 kHz tone clipped (82 % of samples at full scale) — same known item as on
  PAL (source level vs ADC without gain), not new.
- Log before the tests showed a user capture of 216665 frames (about 2 h) with all
  error counters 0.
- NEW, confirmed: signal status is frozen while idle (decoder powered down at stream
  stop). Idle S-Video (nothing connected) reads "ok" after a Composite stream;
  Composite reads "no signal" after an S-Video stream until the next stream. A start
  from a stale unlocked status takes +3.3 s (seen 4 times, each after a 2-3 frame
  stream or stale 0x60/0x82) but delivers good frames. Explains both 2026-12-03 input
  quirks. Documented in LINUX-DRIVER.md §13 with a proposed fix; not applied.
- Left: input 0 Composite, YUYV, status ok. Docs/notes edited, not committed.

## Session — 2026-12-08 — Windows port (WinUSB + DirectShow), testing in VrecordQt6
Host: Windows 10 Pro 19045 (harrypm's main PC), Claude Code in VS Code.
Prompt (verbatim): "clone my GV-USB2 repo locally and lets make a windows driver testing
in Vrecord QT6".

Starting state (hard data):
- `gh repo clone harrypm/GV-USB2-Universal` -> C:\Users\user\GV-USB2-Universal, master
  6d7a43b (= origin). Branch `windows-port` created for this work.
- `Get-PnpDevice` (VID_04BB): the GV-USB2 is plugged in. Composite parent
  `USB\VID_04BB&PID_0532\000000000000001` = usbccgp (Microsoft usb.inf);
  MI_00 / MI_01 / MI_02 have NO driver (official I-O DATA driver not installed).
- Shell is not elevated. Zadig 2.9 present (Downloads, C:\Program Files\misrc).
- Toolchains: MSYS2 UCRT64 gcc 16.2.0, libusb 1.0.30 (static .a available), cmake,
  ninja, make; mingw headers dshow/strmif/dvdmedia/dxva2api/ksmedia; VS 2022 + SDK/WDK.
- vrecord (C:\Users\user\vrecord, main d918af0 + uncommitted 2026-12-08 work):
  UVC mode (DEVICE_INPUT_CHOICE 3) on Windows = ffmpeg `-f dshow -i video=X:audio=Y`;
  modes from `-list_options` (`pixel_format=.. min s=WxH fps=..`); the script sets
  colour/field/DAR itself from the chosen size (setparams), no -fps_mode (device
  timestamps pass through to MKV).
- ffmpeg 9.0.1 source (C:\Users\user\vrecord-build\ffmpeg-9.0.1\libavdevice\dshow*.c)
  read for the filter contract: pins need IKsPropertySet PIN_CATEGORY_CAPTURE and
  IAMStreamConfig; VIDEOINFOHEADER2 preferred; colour info read from VIH2
  dwControlFlags (AMCONTROL_COLORINFO_PRESENT), interlace flags NOT read; with no
  options it uses IAMStreamConfig::GetFormat as the default; video/audio timestamps =
  IMediaSample time (0 = "missing", falls back to graph time) + graph start time.
- libgvusb2 vs the stable kernel driver: PAL V-window fix present (tw9910_set_std);
  missing: whole-frames-only rule (371a8d6), audio capture.

Design decisions (this session):
- Windows path = libgvusb2 over libusb/WinUSB (as PLAN.md Phase 3) but with a native
  DirectShow source filter DLL instead of softcam: softcam is RGB24-only, video-only and
  needs a running host app; vrecord needs untouched UYVY 4:2:2 + PCM audio. The DLL opens
  the stick in-process when the graph runs.
- Devices: "GV-USB2 Composite", "GV-USB2 S-Video" (one video CLSID, two category
  instances, input from the instance's property bag) and "GV-USB2 Audio".
- Timestamps: video = first-frame arrival anchor + frame sequence x frame period (CFR,
  gaps only where frames were really lost); audio = sample count from its own anchor,
  lost iso packets filled with silence.
- Manual step for harrypm: Zadig -> WinUSB on Interface 0 and Interface 2 (admin).

Work done (branch windows-port, uncommitted):
- libgvusb2: GVUSB2_ERR_NO_DRIVER + Windows error texts; explicit enumerate+open (probe
  on this PC with no driver: device found, hi-speed, interfaces 6/1/2 altsettings,
  `libusb_open` -> LIBUSB_ERROR_NOT_FOUND = "no WinUSB"); whole-frames-only rule ported
  from the native driver (+ stats.partial); frame sequence numbers
  (gvusb2_start_streaming_ex, gvusb2_frame.seq); audio capture (audio.c: interface 2,
  ADC init, 8x8 iso transfers, 1 s ring, silence for lost packets, delivery thread,
  gvusb2_audio_start/stop); one refcounted libusb event thread shared by video + audio
  (stop = cancel + drain wait, not thread join); decoder powered up before the lock wait
  and before standard detection (fixes the frozen-STATUS1 restart, Linux finding
  2026-12-04, in the userspace lib only); time-based waits; gvusb2_sleep_us (Windows
  skips sub-ms sleeps: Sleep(1) = up to 15.6 ms).
- tests/test-assembler.c: starts now need a frame-end marker; new test_partial_dropped
  and test_resync_safety_net. All pass (UCRT64).
- gvusb2-capture: Windows (binary stdout, no SIGPIPE), `-a FILE.wav`, `--audio-only`.
- CMakeLists.txt (new): libgvusb2, gvusb2-capture, test-assembler, Windows
  gvusb2-dshow.dll; static libusb/winpthread/libgcc/libstdc++ (objdump: only Windows
  system DLLs + UCRT api-sets).
- src/windows/dshow/: DirectShow source filters without the base classes (filter.cpp,
  formats.cpp, session.cpp, common.cpp, dllmain.cpp, .def). Registration per user
  (HKCU) or machine (HKLM), FilterData via quartz IAMFilterData.
- scripts/windows/install-windows.ps1 (install / -Check / -Uninstall / -Machine),
  docs/INSTALL-WINDOWS.md.

Bugs found and fixed on the way:
- regsvr32 crashed (0xC0000005) in DllInstall, Release build only. gdb: a direct
  `call 0x300000000`. Cause: the locally declared IAMFilterData interface sat in an
  anonymous namespace, so GCC -O3 devirtualised CreateFilterData to
  __cxa_pure_virtual (weak, unresolved). Fixed by giving the type external linkage.

Verified (hard data, no WinUSB yet):
- Build: 0 warnings; ctest/test-assembler all passed.
- `gvusb2-capture` -> "the GV-USB2 has no WinUSB driver — install WinUSB with Zadig ...".
- install-windows.ps1 -> installed to %LOCALAPPDATA%\Programs\GV-USB2-Universal,
  registered for the user, FilterData written; reports MI_00 / MI_02 "NO DRIVER".
- vrecord's ffmpeg-ma (9.0.1) `-list_devices`: "GV-USB2 Composite" (video),
  "GV-USB2 S-Video" (video), "GV-USB2 Audio" (audio) -> per-user registration is
  enumerated by the system device enumerator.
- `-list_options`: 8 video caps, e.g. `pixel_format=uyvy422 min s=720x576 fps=25 ...
  (tv, bt470bg/bt470bg/bt709, left)`, NTSC 29.97..29.9701; audio `ch=2, bits=16,
  rate=48000`.
- ffmpeg 9 `-list_options` also opens the device (to list crossbar options): it calls
  GetFormat (our standard detection) and connects. Harmless; costs the detection time.
- Capture attempt without WinUSB: SetFormat PAL UYVY, both pins connected, Run fails;
  log: "open: the GV-USB2 has no WinUSB driver ..."; ffmpeg: "Could not run graph".
- Device Manager: MI_00 / MI_01 / MI_02 "I-O DATA GV-USB2", problem code 28.

Follow-up (harrypm sent a VrecordQt6 screenshot: UVC input preview "Error opening input
files: I/O error"):
- Filter log: every attempt still "no WinUSB driver". harrypm had run Zadig: MI_00 =
  WinUSB (libwdi oem111.inf, 21:23:21) but **problem code 10, status 0xC000000D
  (STATUS_INVALID_PARAMETER)** — Kernel-PnP event 411 "had a problem starting".
- Descriptor dump (scratch descdump.exe, libusb, no open): interface 0 alt 0 has ep 0x81
  INTERRUPT with wMaxPacketSize 0 (+ ep 0x82 isoc 0); alts 1-5 have 0x81 interrupt 2 B
  and 0x82 isoc 768 / 1020 / 1024 / 2x1024 / 3x1024. Interface 2 alt 0: 0x84 isoc 0;
  alt 1: 0x84 isoc 256, bInterval 4. A zero-size INTERRUPT endpoint is invalid (only
  isoc may be 0 in a default setting); WinUSB opens the default setting's pipes at start
  and refuses -> WinUSB cannot drive Interface 0 of this stick. Linux tolerates it.
- MI_02 got WinUSB a moment later and STARTED (no problem code).
- Audio over WinUSB proven with scratch audioprobe.exe (claim 2, alt 1, ADC init, 8x8
  iso): 5.007 s wall -> 965180 B = 5.027 s of 48k stereo s16, 0 errors, 0 empty;
  astats: RMS -8.2 dB, peak -4.9 dB, zero crossings 0.041642 x 48000 / 2 = 999 Hz ->
  a clean 1 kHz tone on both channels (source connected).
- Packet sizes: 4845 x 192, 94 x 190, 77 x 194, 13 x 128, 2 x 126, 1 x 226: the audio
  is a BYTE stream (samples straddle packets). Fixed audio.c: never trim a packet (it
  dropped len % 4); overruns drop whole frames only (adropped). Rebuilt, tests pass,
  reinstalled.
- install-windows.ps1 -Check now shows the driver, its problem code, and accepts libusbK.
- libusbK and libusb0 drivers are already on this PC (System32\drivers, libusbK.dll).
  Next: Zadig Interface 0 -> libusbK (fallback libusb-win32 if code 10 again).

### Follow-up — "nothing there is a signal being fed so do some automated testing"
- harrypm had bound libusbK to MI_00 (21:50:26, started, problem 0). Every open since
  failed "access denied". libusb debug: `winusbx_open ... (interface 2): [5] Access is
  denied`. A raw CreateFile loop on MI_02's path: 100/100 OK; handle scan (whoholds.exe):
  no user process held it. Cause, from libusb 1.0.30 source (and master): composite_open
  calls winusbx_open once per sub-API (libusbK, WinUSB) and each call opens ALL
  WinUSB-like interfaces -> MI_02 (WinUSB, exclusive) opened twice. Fixed with
  packaging/windows/libusb-1.0.30-composite-subapi.patch (open/close only own sub-API),
  scripts/windows/build-libusb.sh (download, sha256 fea36f34..., patch, static build in
  UCRT64), CMake picks build/libusb up / warns on stock libusb.
- First raw capture (gvusb2-capture -t 10 -a): PAL detected, 232 frames, 0 errors; WAV
  valid (MediaInfo v26.10 + ffprobe: 10.290 s 48k/16/2). Picture black: vrecord's
  test-signal playout (the ffmpeg feeding the Intensity) had stopped.
- Reference from the Intensity Pro 4K analog out driven by me (bounded runs, 40-150 s):
  `smptebars` 720x576 setfield=tff -c:v v210 (vrecord's PAL playout form; bff and
  wrapped_avframe were refused) + aevalsrc 1 kHz -12 dBFS.
- Bars: picture complete and correct; chroma within 3 of ref; luma x1.25 and 100 % white
  clipped at 254 with contrast 0x80 -> 0x64 = unity (grey 176.8, white 231.6, black
  15.5). Default changed in tw9910.c (Linux driver still 0x80 - noted).
- URB error burst at stream start (141..18988 ERROR_INVALID_PARAMETER in the first
  0.5-1.3 s, desync 1). Not start-frame collisions (staggered submit did not help; libusb
  already sets ISO_ALWAYS_START_ASAP = 0x21, confirmed against libusbK's header). Cause:
  starting on an endpoint left at altsetting 5. Fix: alt 0 -> alt 5 at each stream start,
  alt 0 at stop. After: 0 errors / 0 desyncs on clean starts; after taskkill of a
  capture: 0 errors (one desync). Staggered submit reverted.
- ffmpeg dshow (vrecord flags), explicit PAL UYVY 20 s FFV1+PCM: 499 frames, all 40.0 ms,
  MediaInfo Constant 25.000, audio 20.000 s, 0 errors; Auto: detected PAL, same.
- Field order / sync (testsrc2 50p -> tinterlace TFF, flash + beep every 2 s): idet TFF
  524/524; audio +14.1 ms after video, drift ~22 ppm. NTSC (720x486 bff 59.94 out):
  auto-detected NTSC 720x480 29.97, idet TFF 629/629, 0 errors (sync pattern not
  frame-aligned in NTSC: offsets sawtooth, not a capture fault).
- VrecordQt6 (installed Vrecord.exe, now the Qt6 app) `--cli --scratch`: uvc-devices
  lists GV-USB2 Composite / S-Video / Audio and the 8 modes; `preview 5` 66 frames;
  `record 20` PASS; file: FFV1 v3.4 720x576 4:2:2, 500 frames = 20.000 s constant 25,
  interlaced TFF, BT.601 PAL / BT.470BG / BT.709 limited, PCM s24le 20.000 s, grey 176.6,
  tone -20.3 dB. DAR 16:9 came from harrypm's config (ASPECT choice), not the driver.
- Edges: rows 574-575 Y 16.0 (PAL ceiling, as Linux); right columns 718-719 U=255 V=0
  (BT.656 EAV start?) - bridge H window a few bytes late; documented, not fixed.
- Docs: INSTALL-WINDOWS (libusbK on Interface 0, build-libusb, vrecord CLI example),
  WINDOWS-DRIVER.md (new, measurements), README, DEV-NOTES, PLAN Phase 3 note.
- Installed build: %LOCALAPPDATA%\Programs\GV-USB2-Universal (per-user registration).
  Nothing committed.

### Follow-up — "auto switch is not working but we have picture!" (+ "note drift info and
### technical info in docs")
- harrypm's screenshots (VrecordQt6 window, UVC): PAL EBU bars from the Intensity test
  signal -> clean input preview "UVC GV-USB2 Composite (DirectShow) 24.95 fps" = FIRST
  BY-HAND CONFIRMATION. Then test signal switched to NTSC SMPTE bars (720x486i 29.97):
  preview torn / repeated bands at 23.19 fps — the filter kept the PAL format. Input
  meter "no audio": his UVC audio device is not set.
- ffmpeg 9.0.1 dshow_check_event_queue: EC_COMPLETE / EC_DEVICE_LOST / EC_ERRORABORT ->
  eof -> AVERROR(EIO); the media event handle wakes its wait.
- vrecord: followInputMode() relaunches the DeckLink preview on a detected mode change
  unless the standard is enforced; returns at once for UVC. FrameFeed::ended only shows
  "stopped: ...".
- gvusb2-dshow: per-pin monitor thread (500 ms): health (disconnected / all transfers
  dead) -> EC_ERRORABORT; video: locked source of the other line rate on 2 polls ->
  log, LastStandard, EC_ERRORABORT. Graph pointer under its own mutex (Stop() holds the
  filter lock while joining the monitor). Built; installed 22:37 (the in-use DLL moved
  aside: install-windows.ps1 now renames a loaded file to *.old). NOT hardware-tested:
  harrypm's preview (ffmpeg 50776, old DLL) and test-signal playout hold the stick and
  the Intensity output.
- vrecord change NOT applied: another session is editing vrecord now (BackendController,
  MainWindow, DeckLinkDiscovery... — DeckLink analog connector Auto; MainWindow.cpp saved
  22:34). Prepared dev-notes/vrecord-uvc-preview-follow.patch on a copy of the current
  BackendController.cpp: restart a UVC preview that ended by itself after streaming when
  UVC size + rate are Auto (1 s delay, max 3 in 30 s), else explain. `git apply --check`
  clean; not compiled.
- Docs: WINDOWS-DRIVER.md §7 (new) A/V timing, offset and drift (timestamp model, why,
  per-event table, drift table 10 min .. 4 h, EBU 40 ms lead reached ~41 min, asetrate
  post-fix, planned audio clock recovery), §8 standard change + unplug, §9 measurements;
  INSTALL-WINDOWS (A/V sync on long tapes, Standard changes); protocol notes (interrupt
  ep, contrast gain, right edge, audio byte stream, ADC clock ppm, level).

### Follow-up — "install the driver" (23:30)
- State found: driver installed + registered (22:37 build), MI_00 libusbK / MI_02 WinUSB
  ok; vrecord had been reinstalled at 23:28 (Vrecord.exe 22:49 build, other session) and
  was running; ffmpeg-ma lists GV-USB2 Composite / S-Video / Audio.
- Rebuilt, ctest pass, reinstalled; the *.old copy removed; installed DLL = build (cmp).
- Post-install check (ffmpeg dshow 4 s, video+audio): ENDED EARLY — "audio: all USB
  transfers failed - ending the stream" 0.5 s after audio start. Cause: the new monitor
  polled gvusb2_check_stream() during the video start (streaming=1, lock wait, no
  transfers yet) -> GVUSB2_ERR_USB. Fix: video_running / audio_running flags (set after
  submit, cleared at stop); dead only when running with 0 live; audio covered too.
  Rebuilt, reinstalled (cmp equal), 3 x 6 s captures: 151 frames, ~607 audio chunks,
  0 errors, no false end.
- Still untested: the PAL<->NTSC switch ending the stream (needs the Intensity output;
  vrecord was running). vrecord patch still not applied.

### Follow-up — "fix audio not showing up, also this should auto select in vrecord when
### video is selected, and reload the driver" / "audio was not missing" / "just not auto
### selected" (23:55 – 00:01)
- ~/.vrecord.conf: UVC_AUDIO_DEVICE "GV-USB2 Audio", size Auto, format uyvy422, scan
  "Interlaced (bottom field first)" (should be top field first - told harrypm).
- Filter log: GUI previews at 22:42 and 23:52 did `SetFormat: PAL` with NO detection
  first while the source was NTSC -> monitor ended them after 1 s. Cause (driver bug):
  vrecord passes `-pixel_format uyvy422` (size Auto) -> ffmpeg skips GetFormat and takes
  the first matching cap = always PAL. Fix: GetStreamCaps orders each PAL/NTSC pair
  with the detected standard first (videoModeAt(i, first)); detection fallback cached per
  filter. Built, ctest pass, installed ("reload the driver"; harrypm's running preview
  ffmpeg kept the old DLL, moved aside). Not hardware-tested yet (his preview + test
  signal hold the stick and the Intensity).
- vrecord had a new commit 13de4e3 (other session; tree clean at 23:58). Applied in
  C:\Users\user\vrecord (uncommitted): Uvc::pairedAudioDevice (UvcCapture.h), UVC video
  combo selects its paired audio (MainWindow), self-test cases, and
  dev-notes/vrecord-uvc-preview-follow.patch (BackendController). Line endings CRLF kept.
  Scratch build (cmake/ninja, DeckLink include from vrecord-build) OK; warnings are
  pre-existing. CLI (--scratch): None -> S-Video => GV-USB2 Audio; Behringer -> OBS
  Virtual Camera => Behringer kept; -> Composite => GV-USB2 Audio. (The CLI cannot set
  "None" cleanly: pre-existing compare of "" vs the label.) Installed vrecord not updated.

### Follow-up — "also controls are not exposed on the win driver yet inside vrecord"
### (2026-12-09 00:05 – 00:30)
- Driver: video filter now has IAMVideoProcAmp (brightness -128..127, contrast 0..255
  def 100, hue -128..127, saturation 0..255 def 128, sharpness 0..15) and
  IAMAnalogVideoDecoder (NTSC_M | PAL_B, lock / line count from the capturing process).
  Cross-process: controls saved in HKCU\Software\GV-USB2-Universal\Controls, applied at
  open and live by the capturing pin's 500 ms monitor; status published to ...\Status
  (REG_BINARY, fresh 3 s). The panel process never opens the stick. Built, installed.
- vrecord (C:\Users\user\vrecord, uncommitted): UvcControls Windows backend (binds the
  DirectShow filter by friendly name per operation; controls from GetRange, values via
  Get/Set, signal line from get_HorizontalLocked / get_TVFormat, standard combo via
  put_TVFormat, detected/current lines for "Follow the input signal", fieldOrder from
  VIH2 interlace flags, CLI uvc-controls / uvc-reset); qt6/CMakeLists links strmiids.
- Tests (no source on the input; registry backed up to scratchpad\regbackup and restored
  after): CLI listing shows 5 controls with the driver ranges; contrast=120
  saturation=140 saved in both stores, driver log "opened and set up (... contrast 120
  ... saturation 140 ...)"; brightness 60 → no-signal black Y 15.0 → 75.0;
  brightness -10 set from the CLI mid-capture → driver "control Brightness = -10"
  0.26 s later, Y 74.7 → 4.7 (one mixed frame); signal line during capture "No signal /
  not locked - NTSC-M"; uvc-reset → 100/128/0/0/0 and vrecord's saved values removed.
- Left OBS alone: it had DeckLinkAPI loaded and obs-ffmpeg-mux running.

### Follow-up — "composite and S-Video are 2 modes not 2 devices" / "Presentation wise"
- Changed to one video device "GV-USB2" + "GV-USB2 Audio" (as on Linux: V4L2 inputs).
  Input = HKCU\Software\GV-USB2-Universal value Input (0/1), set through IAMCrossbar on
  the capture filter (inputs Composite / S-Video → output video decoder), used at every
  open, switched live by the capturing monitor. libgvusb2 gvusb2_set_input() now allowed
  while streaming (kernel vidioc_s_input does the same: INFORM mux bits only).
  Registration deletes the old S-Video instance and renames the Composite one (same
  instance key); installer -Check prints the friendly names, the chosen input, and warns
  if the old S-Video device is still registered.
- vrecord: Input combo on Windows from the crossbar (connector names as V4L2 drivers name
  inputs), Route on choose, saved per device, applySaved restores it, refreshStatus
  follows changes from other apps. pairedAudioDevice: "<name> Audio" also when no input
  word was stripped ("GV-USB2" → "GV-USB2 Audio"; standalone test of 7 names OK).
- Tests: ffmpeg -list_devices shows "GV-USB2" (video) and "GV-USB2 Audio" only. vrecord
  CLI (scratch build needs VRECORD_PACKAGE_ROOT=%LOCALAPPDATA%\Programs\vrecord for
  ffmpeg, and `uvc-devices` before `set UVC_VIDEO_DEVICE=GV-USB2`): Behringer audio →
  choosing GV-USB2 picked GV-USB2 Audio; input=Composite (Composite | S-Video);
  input=S-Video saved Input=1, log "input set to S-Video". Live: capture opened on
  S-Video, CLI chose Composite at 8 s → "input switched to Composite while capturing"
  0.22 s later, 302 frames, 0 gaps, frame times 33.3/33.4 ms throughout; assembler
  desyncs=1 overflows=2 at the switch. No source connected, so the picture from either
  input is untested. Registry restored afterwards.
- harrypm's vrecord config remembers "GV-USB2 Composite": choose "GV-USB2" once.

### Follow-up — "reload the driver and open vrecord" (01:50 – 01:54)
- Found harrypm's open Vrecord = portable 1.1.0 (vrecord/Release/artifacts, built 12-08 23:42,
  before the one-device change): its preview kept failing on "video=GV-USB2 Composite"
  (I/O error, the name no longer exists); it is also playing the NTSC test signal out of
  the Intensity into the stick. Left it running (it is the source).
- Reload: installed DLL already = latest build (hash 1B89619D…, no source change since
  00:21); re-ran `install-windows.ps1 -Build scratchpad\build-win` -> registered GV-USB2 +
  GV-USB2 Audio, input Composite, libusbK/WinUSB ok.
- First REAL-SOURCE run of the one-device driver: ffmpeg dshow "GV-USB2" 3 s -> detect NTSC,
  "signal locked", 92 frames, dropped 0, gaps 0, desyncs 0, overflows 0; YAVG 103.8 steady.
- ~/.vrecord.conf: UVC_VIDEO_DEVICE(_NAME) "GV-USB2 Composite" -> "GV-USB2" (backup
  scratchpad\hwtest\vrecord.conf.before-gvusb2-rename).
- Opened the dev vrecord via scratchpad\launch-vrecord-dev.cmd (UCRT64 PATH +
  VRECORD_PACKAGE_ROOT=installed package). Preview: "video=GV-USB2:audio=GV-USB2 Audio",
  NTSC locked, first frame at 01:53:07. One restart at start-up: the first preview was
  stopped 60 ms after the video started (0 frames) and restarted 0.1 s later (cause not
  traced yet; the predicted one-time restart).
- Waiting on harrypm: GUI check of the Input box / controls / signal line on a real source.

### Follow-up — "this is good, the switching speed from NTSC/PAL either driver side or
### vrecord side needs some work however" (01:55 – 02:25)
- Restore point first (harrypm: "this is good"): C:\Users\user\GV-USB2-restore-points\
  windows-one-device-confirmed-2026-12-09(.zip) + note in AI Notebook.
- Logs of harrypm's switching (dev vrecord test signal): PAL->NTSC ≈ 8.3 s. Causes:
  (1) libgvusb2 stream start always slept 700 ms (settle); (2) driver monitor 500 ms x 2;
  (3) vrecord's follow pinned -video_size, so the driver-triggered restart reopened in
  the old standard; (4) a killed capture's status said "streaming" for 3 s, so
  put_TVFormat refused and the panel compared against the killed capture's standard
  (restarted a preview that was opening correctly); (5) vrecord relaunched the preview on
  every PAL<->NTSC raster change (pane reshape), and at every start-up (raster not kept).
- Driver: settle from decoder_cfg_ms (setup / set_standard / set_input / power-up);
  monitor 200 ms x 3; readStatus drops "streaming" of a dead pid; get_TVFormat idle =
  LastStandard; open/setup/start times in the log.
- vrecord: restart-on-end 150 ms (count resets after a 3 s+ stream); Windows + Auto: no
  size pin, ignore while the preview is starting, fallback restart after 1.5 s only if
  the device kept capturing the old standard; SD->SD raster: no relaunch; learned raster
  in QSettings uvc-raster/<device>.
- Measured (dev-notes/switch-timing): open-to-frame 2.20-2.31 -> 1.55-1.60 s; stream
  start ~930 -> 140-280 ms; switch (ffmpeg loop) 3.36-3.68 -> 2.50-2.69 s; through the
  vrecord preview 3.32-3.58 s (7 switches, no wrong restarts, 0 relaunches once the
  raster is kept). First frames' chroma/levels equal to steady in all 8 new captures
  (A/B: old driver had one off first NTSC frame - pre-existing). vrecord self-test 35/0.
- ~/.vrecord.conf: UVC_SIZE/FPS back to Auto (the old follow had pinned 720x480/29.97;
  backup scratchpad\hwtest\vrecord.conf.before-auto-restore).
- Remaining per switch: setup ≈ 450 ms (≥ 5 control transfers per TW9910 write), ffmpeg
  graph build (video + audio) ~1 s, ffmpeg stop after EC_ERRORABORT ~0.3 s.

### Follow-up — "im just getting io error" (07:40 – 08:00)
- Not the driver. Feed logs + driver log: the dev VrecordQt6 (scratch build, PID 22740,
  opened 02:20) kept its preview on the GV-USB2 all along (ffmpeg 28872, 5 h 16 min, then
  it followed harrypm's NTSC->PAL 07:37:50 and PAL->NTSC 07:38:54, ≈ 2.5 s from detection
  to first frame each). harrypm was in the portable Vrecord 1.1.0 window
  (vrecord\Release\artifacts\vrecord-qt6_windows_1.1.0, built 08/12 23:42 - before the
  switch-speed changes): every open there got "access denied" in the driver, and ffmpeg
  showed only "Error opening input files: I/O error". Its 07:37 attempts were a second
  cause behind the same text: the old name "GV-USB2 Composite" (not found).
- Closed the dev window (taskkill, graceful; its ffmpeg went with it). harrypm's window
  had the stick from 07:44:09 (PAL->NTSC there, old vrecord code: 7.4 s).
- MY FAULT, 07:47:49: a CLI busy-test preview took the stick for 5 s right after
  harrypm's stream ended for a PAL->NTSC change; their restart at 07:47:49.7 got
  "I/O error"; their retry at 07:47:57 worked. Rule: no hardware runs while harrypm
  uses the device.
- vrecord fix (uncommitted): FrameFeed takes the reason line above ffmpeg's "Error
  opening input" wrap-up ("Could not run graph (... already in use ...)", "Could not find
  video device with name [..]"); Uvc::deviceHolder (Platform.cpp, Windows: driver's
  Status\Signal pid + parent, PID-reuse check) names the holder in the UVC preview
  message; sessionFailure gets both reasons (+ Windows "[x @ 000001..]" context strip);
  CLI preview prints the last status when 0 frames. Tests: feed log showed the real
  reason line (busy run 07:47:04); deviceHolder probe on live status -> "ffmpeg-ma.exe
  (PID 46484), started by Vrecord.exe (PID 20136)"; self-test 28 pass / 8 fail = the 8
  that need ffmpeg or the card (run without a package root on purpose: harrypm was
  using both); driver log untouched by the tests.
- Docs: INSTALL-WINDOWS.md troubleshooting rows (one program at a time; old name).
- 07:57 harrypm: dev launcher -> "no Qt platform plugin could be initialized". Cause: the
  current folder is searched for DLLs before PATH; run from the portable Vrecord folder
  (own Qt6Core.dll, plugins next to its own exe) the dev exe loaded that Qt6Core and found
  no platforms\ next to itself. Launcher now does `cd /d` to the build folder first (old
  copy launch-vrecord-dev.cmd.bak). Verified by launching with the portable folder as the
  working directory: Qt6Core/Qt6Gui/qwindows from C:\msys64\ucrt64, window up, preview
  capturing (07:57:56, NTSC locked).

### Follow-up — "GV-USB2 control and auto switching preview to PAL/NTSC in Vrecord without
### hard stopping, add controls under preview" (08:00 – 08:30)
- harrypm's 07:58 test in the dev window: PAL change -> stream ended -> restart (first
  frame 640x480, old pane shape) -> stopped after 1 frame -> second restart: ~7 s.
- Design: DirectShow dynamic format change instead of ending the stream.
  Driver (filter.cpp/.h): CapturePin::switchStandardLive - new type, buffers sized for
  PAL (decideAllocator), peer QueryAccept; S_OK -> stopVideo, mt_/mode_ updated,
  startVideo(new std), new type on the first sample (SetMediaType); else end as before.
  ffmpeg-ma: vrecord patch Release/vendor/ffmpeg-ma/0102-dshow-allow-format-change.patch
  (dshow option allow_format_change: QueryAccept S_OK for same-subtype video, sample
  type -> PARAM_CHANGE side data on the next packet; rawvideo has CAP_PARAM_CHANGE,
  fftools reconfigures the filter graph). Built only libavdevice in
  C:\Users\user\vrecord-build\ffmpeg-9.0.1 (originals in scratchpad\pre-live-switch);
  dev package copy scratchpad\vrecord-pkg-dev (installed Vrecord untouched).
  vrecord: Uvc::Settings::followFormat -> -allow_format_change 1 (Windows, size+rate
  Auto, Follow on, ffmpeg has the option: ffmpegHasDshowOption); FrameFeed
  sourceFormatChanged ("video format change: WxH") -> raster kept, "streaming (..., now
  720x576 - followed without a restart)" (keeps the picture); onUvcStandardChanged: no
  restart while following (announced once per standard); Follow toggle relaunches the
  preview; device controls under the input preview for Input Mode UVC (one widget moved
  between a slot under the preview and the UVC tab: placeUvcControls); tabPage() helper
  (tab pages sit in scroll areas: m_tabs->widget() never equalled the page - the UVC tab's
  first-visit device listing never ran either); extra screenshot
  vrecord-qt6-01-video-preview-uvc.png. Build scripts' patch lists mention 0102.
- Tests (hardware, Intensity -> GV-USB2, harrypm not using it: dev window closed):
  live-1 (ffmpeg-ma dev, one 38 s capture, 3 switches): driver switch 0.97-1.09 s, picture
  gap 1.26-1.93 s, audio 37.9 s, gaps=0, exit 0. vr-live-1 (installed ffmpeg, no option):
  fallback = end + restart as before. vr-live-2/3 (vrecord CLI preview, dev package): one
  start, 3 switches followed, 0 restarts, one activity line per change. Self-test 28/8
  (8 = ffmpeg/card checks, run without package root). Screenshots: controls under the
  preview with UVC, UVC tab unchanged.
- Launcher now uses the dev package root (old: launch-vrecord-dev.cmd.bak2).
- Open: field order shown as TFF for NTSC at the switch (from the driver; idet corrects it
  later) - pre-existing; OBS/VLC with the live switch untested.

### Follow-up — "commit and push changes" (08:30)
- vrecord (main, as the fork is worked on): 62c53de "Qt6/Windows: GV-USB2 device controls
  under the preview, PAL/NTSC followed without a restart" pushed to harrypm/vrecord
  (13de4e3..62c53de). Not committed there: .vscode/, Release/ci/unix-package-tests.sh,
  Release/shelves/ (not from this work).
- GV-USB2-Universal, branch windows-port (first push of the branch): 0f3abc1 code
  (Windows port + libgvusb2), then docs / dev-notes / this log; switch-timing result
  logs added with `git add -f` (*.log is ignored). dev-notes/vrecord-uvc-preview-follow.patch
  removed (superseded by vrecord 62c53de).
- Not done: Linux build of the libgvusb2 changes; vrecord Linux/macOS compile (CI on push).

### Follow-up — "make a scopes tab ... Device Controls and Scopes are 2 tabs ... copy the
### MISRC GUI / TBC-Tools scopes ... mini selection ... popped out ... grouped together" (08:35 – 09:20)
- harrypm corrected me twice: I first showed OLD doc screenshots committed in the repos
  (tbc-tools docs/Tools/assets ld-analyse-era images, MISRC asset from dev-6d31f96) -
  "where are you pulling this bad old data from? I said misrc gui and tbc-tools";
  then: "MISRC GUI uses an altered version of the base ones on tbc-tools already QT6".
  Rule: read the CURRENT code (git show origin/main:... after a fetch), never doc images.
- Sources: tbc-tools origin/main c439552f (tbc-analyse waveformmonitorwidget/dialog,
  vectorscopedialog Basic page, tbcsource renderRgbParadeScopeImage), MISRC GUI
  origin/main 7de8e42 (parade options RGB/R/G/B/W, Area, 8/10-bit; panel picker,
  pop-outs) + quad-panel-layout e72aad1 (Quad grouping).
- harrypm's choices (AskUserQuestion): Waveform monitor + Vectorscope + RGB parade (no line
  scope); native YUV feed; group window MISRC Quad style; copy the code (GPL-3.0-or-later,
  VrecordQt6 becomes GPL when distributed - harrypm's call).
- vrecord (C:\Users\user\vrecord, uncommitted): qt6/src/scopes/ - copied verbatim:
  amplitude_conversion.h, cvbs_signal_constants.h, theme_color_tokens.h; shim
  tbcmetadata.h (VideoSystem enum + VideoParameters subset); ported: WaveformScope.cpp,
  VectorScope.cpp (graticule helpers verbatim; trace written straight into the buffer),
  RgbParade.cpp (fixed-point, LUTs); ScopeFeed (TCP 127.0.0.1 listener thread, always
  drains), ScopeHub (render thread, coalesces), ScopeWidgets (ScopeView, ScopeSlot with
  picker + MISRC-style dropdowns, ScopeSlotHost pop-out with "Popped out - click to
  return", ScopeWindow F11, ScopeGroupWindow Single/Split/Quad, ScopeDock = Scopes tab).
  MainWindow: under-preview QTabWidget "Device Controls" (UVC only) | "Scopes"; Scopes on
  toggle restarts the preview; saved pop-outs/group window restored at start. Backend:
  scopeFeedArguments (SD -> 720x576 padded, real lines reported via scopeSourceChanged;
  HD halved), UVC + DeckLink attempts with a scope-less fallback; DeckLink captures
  yuv422p10 when scopes on. CLI: scopes SECONDS (frames, Y/Cb/Cr ranges, 3 PNGs),
  scope-settings NAME=VALUE (parity). Self-test: scopes check (75% bars on targets
  worst 1.17 px/1024, 75% white 75.00 IRE, NTSC black 7.50 IRE). Screenshots: Scopes tab
  + 08-scopes (group Quad), user scope settings restored after. CLI.md updated.
- Bug found by hardware test: scope raster from the learned raster (NTSC) while the source
  was PAL -> PAL squeezed to 480 lines and read as NTSC. Fixed: SD fed as 720x576 with the
  real lines at the top + real size from ffmpeg's stream line / live switch.
- Hardware (Intensity bars -> GV-USB2, dev package): PAL 78 frames/8 s, 720x576 625;
  live switch run 359 frames/32 s through 3 switches, 0 restarts, ends 720x480 525; scope
  images checked (bars on targets, NTSC I/Q graticule, 108 IRE super-white visible).
- CPU: 10-bit feed +10 % core ffmpeg / +5 % vrecord -> switched to the capture's own depth
  (8-bit UVC): ffmpeg within noise, vrecord +1-1.5 % core. Render (render thread, only
  visible scopes): WFM 3-4 ms, vectorscope 5 ms, parade 2.8 ms (was 18.8) at panel size;
  full screen 18.5 / 6.7 / 11.4 ms.
- Not tested: the DeckLink preview with scopes on (10-bit capture path) - the Intensity was
  busy playing the test bars; the live GUI (pop-out, group window, F11) - harrypm to check.

### Follow-up — "mini down arrows in boxes, git rid, and the wavefrom calibration needs
### some work for the scopes" (2026-12-09 09:25 – 2026-12-10 00:45)
- Arrows: QToolButton menu indicators on the scope dropdowns hidden (ScopeSlot style
  sheet). Rebuilt (closed harrypm's dev window 53200 for it).
- Calibration: asked; harrypm: "The visualisation", then (after my data) "Driver outputs
  16-235". MY ERROR on the way: I reported "full-range output at the default controls" -
  the controls were NOT default: harrypm had set brightness -15 / contrast 117 / hue 1
  in the dev window at 08:24-08:25 (HKCU GV-USB2-Universal\Controls, and vrecord's own
  copy HKCU vrecord\vrecord-qt6\uvc-controls\GV-USB2 4096/4097/4098, which vrecord writes
  back when the device is chosen). Corrected to harrypm in the reply. Both backed up
  (scratchpad\calib\*.reg) and reset to 0 / 100 / 0.
- Measured (dev-notes/levels: calib.sh, calib-tool.sh, calib.py, results/): at the real
  defaults PAL was 1-3 % off (black 15.4, white 231.5, chroma +2-3.5 %); NTSC kept the
  Intensity's 7.5 IRE setup (black 33.9, gain 0.925, chroma -5 %). TW9910 CNTRL1 0x0c =
  0xcc (SET7 off). SET7 removes the setup as an offset only. Final registers: PAL bright
  +1 / contrast 101 / SAT_U 126 / SAT_V 124 / CNTRL1 0xcc; NTSC +1 / 108 / 137 / 134 /
  0xdc. libgvusb2: level_cal per standard, setters keep pa_* and write trims around it,
  apply_levels in gvusb2_setup + gvusb2_set_standard (live switch too). Through
  DirectShow at default controls: PAL black 16.5 white 234.7, NTSC 16.1 / 235.4, bars
  within ~1 code luma / 1-2 chroma. NTSC WFM after a live switch: white on 100, black on
  7.5 IRE. gvusb2-capture: --tw REG=VAL. Driver installed.
- Found: ffmpeg-ma patch 0102 lost a format change on the very first samples (-fflags
  nobuffer drops probing packets; the stalled vrecord run at 00:32: 0 frames). Fixed:
  every video packet after a change carries the size; repro with vrecord's exact command
  + a TCP drain (ab/drain.py): 0.6 s / 0.9 s / 4 s switches all 300 pane + 150 scope
  frames. 0102 regenerated (applies to the originals); dev package avdevice updated.
- Reported to harrypm (with the correction of my full-range claim); dev window
  relaunched (scratchpad\launch-vrecord-dev.cmd).

### "commit and push both repos" (2026-12-10)
- vrecord main 7eea39e pushed: scopes (qt6/src/scopes), Device Controls / Scopes tabs,
  scope feed in BackendController, CLI scopes + scope-settings (CLI.md), 0102 update.
  Not committed there (not mine): .vscode/, Release/ci/unix-package-tests.sh,
  Release/shelves/.
- GV-USB2-Universal windows-port 2ec0b8e pushed: level calibration (core.c,
  internal.h, tw9910.c, gvusb2.h), gvusb2-capture --tw, dev-notes/levels, docs, log;
  then this log entry.
- Commands: git add (named paths) / git commit -F scratchpad\commit-*.txt /
  git push origin main | windows-port.

## Session — 2026-12-10 — macOS port: CLI capture, CMIO camera extension, test tools
Host: macOS 15.8.2, Apple Silicon (arm64), Claude Code in VS Code. Xcode 26.3, Homebrew
libusb 1.0.30, pkgconf, cmake, ninja, ffmpeg; XcodeGen 2.49 installed this session.
Prompts (verbatim): "Make the GV-USB2 MacOS Driver git clone my local repo";
"yes create the macos port branch"; "go autonomous".

Starting state (hard data):
- `gh repo clone harrypm/GV-USB2-Universal ~/GV-USB2-Universal` (master 6d7a43b = origin).
  Branch `macos-port` created from origin/windows-port (b8d9d6a, 4 commits ahead of
  master incl. the libgvusb2 level calibration), no upstream, not pushed.
- `system_profiler SPUSBDataType`: GV-USB2 attached (04bb:0532, "I-O DATA GV-USB2").
  A PAL SMPTE bars source was on composite during the session; nothing on S-Video.
- Signing: one "Apple Development" certificate, team ZS5H89RSBX; its only profile was a
  7-day one (free Personal Team). SIP enabled. Camera extensions already active on the
  Mac: Blackmagic, OBS Virtual Camera.

Work done (branch macos-port, uncommitted):
- Makefile: Darwin include fix (`pkg-config --variable=includedir`), V4L2 tools +
  kattach + test-webcam-shared skipped on macOS. `make`, `make check` pass; CMake build +
  ctest pass unchanged.
- First macOS runs: gvusb2-capture 10 s free-run 241 frames 0 errors; 3 s audio 0 iso
  errors; PAL detected from bars, picture correct (rendered with ffmpeg and checked).
- gvusb2-capture `--frames N` made exact (was polled every 250 ms: -n 50 wrote 56
  frames; now 50 PAL / 7 NTSC frames = exact byte counts).
- src/macos (XcodeGen project.yml + generated GVUSB2.xcodeproj):
  - GVUSB2Camera system extension (Swift): provider adds "GV-USB2" while the stick is
    plugged in (libusb device-list poll, 1 s); stream formats PAL 720x576@25 / NTSC
    720x480@29.97 as '2vuy' (= UYVY wire format, copy only) with field / colour / aspect
    attachments; open-on-stream like Windows; standard probe at plug-in sets the active
    format; 1 s health + signal monitor, reopen every 2 s after a dead stream; host-time
    timestamps anchor + seq x period with 1 % steering, re-anchor > 4 periods; custom
    string properties inpt / brgt / cntr / satu / hue_ / shrp / stat (read-only).
  - GV-USB2 app: install / update / uninstall (OSSystemExtensionRequest), settings via
    CMIOObjectGet/SetPropertyData, AVFoundation preview with format picker.
  - gvusb2-cmio-selftest: PAL 6 s, 10/10 PASS (148 frames, spacing 39.996-40.003 ms,
    byte-exact copies, format descriptions match).
  - gvusb2-cmio-harness (extension code minus service start): 20/20 PASS (presence,
    PAL probe, properties, 75 frames/3 s, brightness 200 luma 94.9 -> 165.7, PAL->NTSC
    restart with mismatch warning, S-Video no signal / composite relock, stick released).
    First run's one FAIL was the test's expectation (NTSC format on a PAL source still
    runs at 25 fps); fixed in the harness.
- Signed build: `xcodebuild -allowProvisioningUpdates` -> "Personal development teams ...
  do not support the System Extension capability." The extension is therefore not
  installed or tested installed. Unsigned build of app + embedded extension succeeds;
  bundle layout Contents/Library/SystemExtensions/io.github.harrypm.gvusb2.camera.systemextension.
- CLI recording recipe tested: pipe to ffmpeg FFV1 with setfield=tff (field_order tb in
  ffprobe = ffmpeg's top-field-first label for FFV1), WAV muxed with the audio's lead
  trimmed (audio starts ~0.95 s before video: lock wait).
- Docs: docs/MACOS-DRIVER.md, docs/INSTALL-MACOS.md; README, PLAN Phase 4, DEV-NOTES.
  .gitignore: src/macos/Config/Local.xcconfig (team ID), xcuserdata.
- Final clean rebuild (build/macos removed): the gvusb2 static library failed with an
  empty CODE_SIGN_IDENTITY when built for a signed tool; now CODE_SIGNING_ALLOWED=NO.
  xcodegen output identical on regeneration. All targets build; selftest 10/10 and the
  harness 20/20 on 4 further runs (start 889-1010 ms); make + make check pass.

Open (needs harrypm):
- A paid Apple Developer Program team to sign and install the extension, then test it
  in QuickTime / OBS / ffmpeg avfoundation / the app.
- Audio on macOS (Core Audio HAL plug-in), universal libusb + notarized packaging,
  behaviour on a standard mismatch (warn as now, or stop as on Windows).

### "commit and push to my local git server" / "commit and push to my gh then" (2026-12-10)
- Committed on macos-port: 3244888 (gvusb2-capture exact --frames), 9a19977 (macOS
  port: Makefile, src/macos), 7668eee (docs, session log). Local.xcconfig not committed.
- Local Forgejo (LAN address, from the runner's .runner): reachable, but
  sign-in required and no stored credentials; SSH on port 22 is the host's, key refused.
  Not pushed there.
- Pushed to GitHub: `git push -u origin macos-port` (new branch, tracks origin); then
  this log entry.

### "direct input support lets get it usable today without extra apple BS" (2026-12-10)
Goal: capture from the stick in vrecord on macOS without the camera extension (which
needs a paid Apple team). No password turned out to be needed: libusb opens the stick
as the user.
- gvusb2-capture `--mkv` (src/tools/mkv-live.h): a live Matroska stream, rawvideo UYVY
  (interlaced TFF, 4:3, BT.601) + PCM 48 kHz stereo, timestamped like the DirectShow
  filter (host-clock anchors, then seq x period / pos / 48000; time 0 = first frame,
  earlier audio dropped to the sample). `--no-audio`, `--list` (counts sticks without
  opening: new `gvusb2_count_devices()`), `--detect` (PAL / NTSC / none). With `-o PATH`
  the output opens before the device (a FIFO waits for its reader). A reader closing
  the pipe ends the capture with exit 0.
- macOS error text: a refused open = another program has the stick (was the Linux udev
  hint).
- Tested: 4 s to a file (ffprobe: rawvideo uyvy422 720x576 tff, SAR 16:15, bt470bg;
  audio from 0); pipe into ffmpeg FFV1 + pcm_s24le 3 s, the capture ended by itself when
  ffmpeg closed (0 missing frames); make check passes.
- vrecord (Qt6 + script, local worktree, not committed): the stick is listed on the UVC
  tab as GV-USB2 Composite / S-Video + GV-USB2 Audio; preview / scopes pipe
  gvusb2-capture into ffmpeg; recordings wrap the record command
  (`gvusb2-capture ... -o - | ffmpeg -f matroska -i pipe:0 ...`). Self-test 30 PASS /
  0 FAIL; `VrecordQt6 --cli` record 10 s v210/MOV and 8 s FFV1/MKV from the stick (PAL
  bars, line audio) pass every check; preview 98 frames in 6 s; busy stick reported as
  "in use by another program" in the preview and the recording.
- A 120 s `--mkv` capture straight to a 99%-full disk lost 5 frames (cb_dropped: the
  write blocked the frame callback). Added a writer thread + 64 MB queue; 120 s through
  a pipe afterwards: 0 missing, queue peak 0.8 MB.
- Clock fit over 120 s (timestamps vs arrival): video -16.2 ppm, audio -48.7 ppm vs the
  Mac's clock -> audio 32.5 ppm slow against the picture, ~117 ms/hour. Same counting
  as the Windows filter; open item: lock the audio to the video clock (MACOS-DRIVER §8).
- `-o FIFO`: SIGINT/SIGTERM now interrupt an open still waiting for its reader
  (sigaction without SA_RESTART).

### "lets fix device controls" (2026-12-10)
Goal: vrecord's Device controls panel working for the stick on macOS (input,
brightness, contrast, saturation, hue, sharpness, signal status, PAL/NTSC following),
without opening the stick from the panel (one owner at a time).
- src/tools/shared-controls.h: the Windows registry model as two files in
  ~/Library/Application Support/GV-USB2-Universal: `controls` (key=value; any program
  writes it whole and renames it into place) and `status` (the capturing process, every
  250 ms and at its stop; current for 3 s). GVUSB2_SHARED_DIR overrides the folder.
- gvusb2-capture: the input and picture controls come from `controls` (options win),
  re-read every 250 ms while capturing and applied live with the library's setters
  (logged); the status is published from the main loop; `--no-shared`. The "source is
  now X but forced to Y" warning prints once per change instead of every second.
- Tested on PAL bars: brightness 200 written mid-capture -> luma 108 -> 180 on the next
  poll; input composite -> S-Video -> composite mid-capture (no signal, then locked);
  0 missing frames.
- vrecord (local worktree, not committed): one "GV-USB2" device (gvusb2:video; the old
  per-input ids map to it); the panel's macOS backend writes `controls` and reads
  `status` (status line, standard shown, standard watch); Size/Rate Auto follows a
  PAL/NTSC change as on Windows; deviceHolder names the capturing process from the
  status PID. Self-test 31 PASS / 0 FAIL (new: the panel on a test folder). CLI: a second
  VrecordQt6 set brightness=200 during another's preview -> the capture logged it; a
  recording through the script showed its signal in another instance's panel.

### "looks good commit and push fixes" (2026-12-10)
- macos-port: c25b84d (libgvusb2: gvusb2_count_devices, macOS busy error), 0004ffb
  (gvusb2-capture: --mkv, --list / --detect, shared controls), 2fa7e02 (docs, log);
  pushed to GitHub origin, then this entry.
- vrecord (harrypm/vrecord): branch qt6-macos-gvusb2-direct, d1723c8 (Qt6/macOS: the
  GV-USB2 direct, with its device controls), pushed. gvusb2-capture is not vendored
  into vrecord's packages yet (bin/ symlink for local tests only).

## Session - 2026-12-25 - release cleanup: README, Vrecord Qt6 cross-links

Input (harrypm): "Cleanup GV-USB2 Universal for Release tidy the readme, promote/cross
link Vrecord QT6. as it's first party supported capture app"

- Repo state checked first: `git fetch` on GitHub origin; master 6d7a43b <- windows-port
  b8d9d6a <- macos-port b13466e, one line of history. The Forgejo mirror has the same
  three heads. No tags, no releases, repository private. Work done on a new local branch
  `release-prep` from origin/macos-port (the tip with all three systems).
- README.md rewritten for release: status table per system, "Capture with Vrecord Qt6"
  section (first-party capture app; links to harrypm/vrecord, its releases, and the
  Vrecord steps in each install guide), install quick starts for the three systems, the
  signal, known limits, an architecture diagram of what is built (the old one showed the
  v4l2loopback / softcam plan), repository layout, roadmap. Branch names and dated
  status blocks removed.
- Corrected in the README: the TW9910 is Techwell (Intersil), as LINUX-DRIVER.md says,
  not Toshiba; softcam dropped from the acknowledgments (not used: WINDOWS-DRIVER.md §1).
- Stated from the sources, not assumed: Vrecord Qt6 v1.2.0 is the first release with the
  GV-USB2 code (tag v1.2.0 has the device controls and the macOS direct input; its
  release notes list the GV-USB2). The Linux kernel driver still writes contrast 0x80
  (src/linux/gvusb2.c hw_init): the Rec. 601 calibration of 2ec0b8e is in libgvusb2
  only, so the README claims it for Windows and macOS and lists Linux on the roadmap.
- LICENSE.gpl added: GPL-2.0 text from gnu.org (17984 bytes, SHA-256 edaef632...b233f6),
  as LICENSE asked for before any source distribution; LICENSE points to it. README
  licence heading no longer says "proposed": every source file already carries the SPDX
  line. harrypm to confirm the dual licence before publishing.
- docs/INSTALL-MACOS.md: `git checkout macos-port` and the branch line removed (for the
  merged state); where VrecordQt6 1.2.0 looks for gvusb2-capture (from its source, not
  tested with the packaged app).
- Checked: 36 README links, every relative file and heading anchor exists.
- Open, found on the way: vrecord main (bed36ce, 2026-12-24) describes a GV-USB2 VBI
  frame mode (720x608 / 720x512, `gvusb2-capture --vbi`) "with a GV-USB2-Universal
  driver that has the VBI frame mode"; no pushed branch of this repository has it.
- Not done here: no push, master not moved, vrecord's README not changed (this
  repository is private, a link from the public vrecord README would not open).

### Follow-up - "GPL V3" / "Vrecord already has native support for the driver on all three platforms" / "keep the logs and development notes, scrub any personal information" / "clean up the wording and deployment documentation for Windows and macOS" (2026-12-25)

- VBI question: parked by harrypm (other sessions are finishing it). README unchanged
  there: "VBI lines are not captured yet".
- Licence: GPL-3.0-or-later (the same as Vrecord Qt6). LICENSE is now the GPL version 3
  text from gnu.org (35149 bytes, SHA-256 3972dc97...b36986). 75 SPDX lines changed from
  `GPL-2.0-only OR BSD-3-Clause` to `GPL-3.0-or-later`; the two Info.plist copyright
  strings follow.
  The kernel driver cannot be GPL version 3 only: the kernel accepts MODULE_LICENSE
  "GPL", "GPL v2" and the dual forms, and refuses its GPL-only symbols (videobuf2, USB,
  ALSA) to anything else. So src/linux is `GPL-2.0-or-later` (2 SPDX lines),
  MODULE_LICENSE("GPL"), with the version 2 text as src/linux/LICENSE (was LICENSE.gpl).
  Not built: no Linux machine in this session. New NOTICE file: copyright, the two
  licences, where the device protocol comes from, libusb.
  Open for harrypm: "or later" against "only", and whether anything was copied (not
  only register values and sequences) from the kernel's tw9910.c, which is GPL version
  2 only.
- Personal information, double check over every tracked file (user paths, home paths,
  names, e-mail addresses, host names, user@host prompts, IP and MAC addresses, SIDs,
  team IDs, signing identities, serial numbers, URLs): found the Windows and Linux user
  name in paths (54 places in 12 files: this log, dev-notes test scripts and results,
  WINDOWS-DRIVER.md) and one LAN address in this log. Replaced: `Users\<name>` ->
  `Users\user`, `/home/<name>` -> `/home/user`, in the test scripts `$USERNAME` (they
  still pass `bash -n`), the LAN address -> "LAN address". Kept: the GitHub account name
  (it is the repository's address), the stick's serial 000000000000001 (the same on
  every stick), the example team ID. The git history still has the old lines and the
  commit author e-mail addresses: that needs a rewritten or fresh history before
  publishing, not done.
- docs/INSTALL-WINDOWS.md rewritten as an install guide in the shape of the Linux one:
  requirements, step 1 Zadig, step 2 build, step 3 install, check, use (Vrecord Qt6,
  ffmpeg, without DirectShow, controls), standard changes, A/V sync, update and
  uninstall, troubleshooting. Dated status notes and build-history asides removed or
  turned into troubleshooting rows; the facts are the same.
- docs/INSTALL-MACOS.md rewritten the same way: requirements, build, check, Vrecord Qt6
  (with where to put gvusb2-capture), command-line capture, device controls (table), the
  camera extension, troubleshooting, test tools.
- docs/INSTALL-LINUX.md: already in that shape. Added the clone line and the Vrecord Qt6
  link and version.
- README: Vrecord Qt6 "has native support for this driver on Linux, Windows and macOS";
  licence section; links follow the guides' new headings.
- Checked: 90 links in the README and the three guides (files and heading anchors).

### Follow-up - "License and acknowledgement information should be in sub-docs" / "Lack of visual example at the top using Vrecord" / "QT6 is a context thing, not the actual application name" (2026-12-25)

- Licence and acknowledgments moved out of the README: docs/LICENSING.md (takes over the
  NOTICE file, which is removed) and docs/ACKNOWLEDGMENTS.md. The README keeps three
  lines pointing at them. LICENSE stays at the top (GPL version 3 text).
- Screenshot at the top of the README: docs/images/vrecord-gv-usb2-windows.png. It is
  harrypm's own screenshot of 2026-12-09 09:00 (Vrecord on Windows, "UVC GV-USB2
  (DirectShow)", NTSC bars from the Intensity Pro 4K playout, device controls under the
  picture), cropped from 1515x1111 to 1515x940: the rows below the previews showed a
  user path and a name. It predates the level calibration (brightness -15, contrast 117
  in the controls). The stick was not plugged into the workstation, so no new one was
  taken; a new one at the calibrated defaults should replace it.
- Name: the application is "Vrecord"; Qt6 only says which application of the project.
  "Vrecord Qt6" / "VrecordQt6" -> "Vrecord" in the README, the three install guides,
  WINDOWS-DRIVER.md, two installer messages (setup-linux.sh, install-windows.ps1) and
  five source comments. Kept: the literal command `VrecordQt6 --cli uvc-controls`
  (macOS guide) and "1.2.0 or newer (its Qt6 application)" where the version is named.
  dev-notes and this log keep the old name as written.
- Checked: 104 links and images in the README, the three guides and the two new docs.
- Local Forgejo: harrypm/GV-USB2-Universal was a pull mirror of GitHub; converted to a
  regular repo on harrypm's word (main working copy). Remote `local` in the clone.

### Follow-up - "regarding the notation of locking the audio and video stream data, can you simulate this and test it?" (2026-12-25)

- Branch `av-lock`, cut from `release-prep` (b13c3c9). Not merged.
- New: src/libgvusb2/avlock.c, avlock.h (audio converted to the video clock: two time
  filters, a PI loop, a 48-tap interpolator or nearest-sample), tests/test-avlock.c
  (converter tests and a clock/USB simulation), docs/AV-LOCK.md (method, results,
  limits). Makefile and CMakeLists.txt: avlock.c in the library, test-avlock in the
  tests. README roadmap and WINDOWS-DRIVER.md 7 point at AV-LOCK.md.
- No stick was connected: simulation only. avlock is not called by any capture path.
- Built on the workstation with only the two files (no libusb needed), output in the
  session's temp folder, not in the tree:
  `gcc -O2 -std=c11 -Wall -Wextra -Wshadow -D_GNU_SOURCE -Isrc/libgvusb2 -static -o test-avlock.exe tests/test-avlock.c src/libgvusb2/avlock.c -lm`
  (gcc 16.2, MSYS2 ucrt64). No warnings. `make check` itself was not run here.
- Result, default seed: all pass, 6.3 s. Table in docs/AV-LOCK.md. Seeds 0 to 9 pass.
  Wire stamps: 0.1 ms worst on the deck rows, 1.6 ms on the VCR model, against 79 ms to
  1.3 s of drift without the lock. Callback stamps on PAL: up to 9 ms (8 ms transfers
  against 40 ms frames), and avlock's own error figure does not show it.
- Changed after the first run: the deck rows' clock figures (to carry the documented
  22 and 32.5 ppm as the difference; the macOS figure had the wrong sign), and the
  pass limits, which were set from the results (observed worst plus a margin).
- Changed before the first run, from thinking the model through: arrivals more than
  10 ms off are left out of the time filters instead of clipped (a burst after a
  stall would have bent the filter's rate), and the loop works on a low-passed error.
- Local runners (Forgejo, GV-USB2-Universal-ci, branch `av-lock`, run 5, CI-only commit
  983cb84 with .forgejo/workflows/avlock-check.yml):
  - ubuntu-24.04 (x86-64, gcc 13.3): avlock with ASan + UBSan: all passed, nothing
    reported; `make check`: test-avlock, test-assembler, test-webcam-shared all passed,
    no compiler warnings; cmake + ctest: 2/2 passed.
  - ubuntu-24.04-arm (gcc 13.3): avlock alone, default seed and seed 3: all passed,
    13.3 s; same figures as x86-64. `make check` skipped there (no libusb dev files).
  - macos-15-intel: still waiting for the runner when this was written. Not run.

### Follow-up - "Alright, let's add that." (2026-12-25): time stamps in libgvusb2, the lock in the capture paths

- Asked for: the transfer-level time stamps in libgvusb2 and the lock in the Windows
  DirectShow path. Branch `av-lock`. No stick connected: nothing run on hardware.
- libgvusb2:
  - `gvusb2_frame.t_ns`, `gvusb2_audio_chunk.t_ns`, `gvusb2_now_ns()`: the completion
    time of the transfer (taken at the top of the libusb callback), taken back by the
    packets after the frame end (video; packet interval from the endpoint's bInterval)
    or by what is still queued (audio). stream.c, deliver.c, audio.c, core.c.
  - `gvusb2_audio_set_lock()`, `gvusb2_get_audio_lock_stats()`, environment variable
    `GVUSB2_AUDIO_LOCK`: the library runs avlock itself. Frame times go in from the USB
    thread (also for frames the consumer does not take and for dropped partial frames);
    the audio delivery thread converts and cuts the output into the consumer's chunk
    size, `pos` counting converted frames. Off by default.
  - avlock: `gvusb2_avlock_video_reset()` (video stopped or started again: ratio held,
    offset measured again, audio not interrupted).
  - The lock lives in the library, not in the DirectShow filter: video and audio are two
    filters sharing one session there, and the other consumers get it the same way.
- DirectShow: setting `AudioLock` (HKCU\Software\GV-USB2-Universal, DWORD 0/1/2) read at
  audio start; the lock's state in gvusb2-dshow.log (start, state changes, every 5 min,
  stop). gvusb2-capture: `--audio-lock off|resample|slip`, state in the end lines.
- tests/test-audio-lock.c (new): the library's audio path (ring, take, deliver, frame
  times) with simulated clocks, byte-stream packets of 191 to 193 bytes: chunk times
  within 12 us of the crystal (60 us across an overrun), lock reached, audio against
  frames within 1 sample over 110 s where unlocked it parts by 137 to 1716, pos gap-free,
  no sample out of place, video restart PAL -> NTSC, audio alone bit-exact, API and
  environment variable.
- tests/test-avlock.c: scenario `odd-packets` (5 % of audio packets 16 frames short,
  the next carrying them: what the stick's 126 / 226-byte packets look like). No effect:
  0.09 ms worst (0.125 ms over seeds 0 to 9).
- Built on the workstation in the session's temp folder only (gcc 16.2 MSYS2 ucrt64,
  its libusb 1.0, `-Wall -Wextra -Wshadow`, no warnings): the library sources with
  test-audio-lock, test-assembler, test-avlock (all passed) and gvusb2-capture (links;
  `--help` shows the option). The DirectShow sources: `g++ -fsyntax-only` only, all six
  files clean. The DLL was not built or loaded here.
- Docs: AV-LOCK.md (state, where it is and how to turn it on, new row, still to do),
  WINDOWS-DRIVER.md 3 and 7, INSTALL-WINDOWS.md (experimental switch), README roadmap.
- Local runners (Forgejo, GV-USB2-Universal-ci, branch `av-lock`, run 7, CI-only commit
  on top of 7b5a28a), all four jobs succeeded:
  - ubuntu-24.04 (gcc 13.3): test-avlock, test-audio-lock, test-assembler under ASan +
    UBSan: all passed, nothing reported. `make` + `make check` (4 tests): all passed, no
    compiler warnings. cmake + ctest: 3/3.
  - macos-15-intel (Apple clang 17): `make` + `make check`: all passed, no warnings.
    (The macOS job of the earlier run 5 also finished: passed.)
  - ubuntu-24.04-arm (gcc 13.3): test-avlock alone: passed. No libusb there, so
    test-audio-lock did not run on arm64.
  - windows-cross (mingw-w64 gcc 13 on ubuntu-24.04, libusb 1.0.30 with the project's
    patch): gvusb2-dshow.dll, gvusb2-capture.exe and the three test programs build and
    link, no warnings in the project's code; the DLL needs only system DLLs. Not run.
    Artifact `gvusb2-windows-cross`. The first attempt (run 6) failed in an existing
    file, src/windows/dshow/common.cpp: Ubuntu's mingw-w64 dshow.h pulls in strsafe.h,
    which bans `_snwprintf`; the CI job now defines STRSAFE_NO_DEPRECATE. The documented
    MSYS2 build is not affected (its headers passed the syntax check), the source was
    not changed.
- Not done: the DLL built with the documented MSYS2 toolchain, anything on a stick.

### Follow-up - "Yes, you can build." (2026-12-25): the Windows build with the documented toolchain, installed

- Asked where (standing rule: no build folders on the workstation without a yes for the
  exact path): `L:\gvusb2-build`, and to install with a backup of the driver in use.
- Source: `av-lock` a1f945e, clean tree. MSYS2 UCRT64, gcc 16.2.0.
  - `scripts/windows/build-libusb.sh /l/gvusb2-build/libusb`: libusb 1.0.30, SHA-256
    checked, patch applied, 39 s. Warnings in libusb's own os/windows_winusb.c only.
  - `cmake -S . -B /l/gvusb2-build/build -G Ninja -DCMAKE_BUILD_TYPE=Release
    -DGVUSB2_LIBUSB_DIR=L:/gvusb2-build/libusb` (libusb 1.0.30 found, static),
    `cmake --build`: 26/26, no warnings in the project's code. `ctest`: 3/3 passed
    (assembler, avlock 6.5 s, audio-lock 4.2 s).
  - gvusb2-dshow.dll 2 262 036 bytes (sha256 5A8585496145EC4E...), gvusb2-capture.exe
    1 004 847 bytes (7AFCAA5B44059426...); both need only system DLLs.
  - Folder 13.8 MB. L: free 69.82 GB before, 69.81 GB after.
- Backup of the installed driver (10 December build: dll 0CC00A548374F89F..., exe
  585AD81FC4910095...) in `%LOCALAPPDATA%\Programs\GV-USB2-Universal.backup-2026-12-10`.
- `scripts\windows\install-windows.ps1 -Build L:\gvusb2-build\build`: installed per user,
  registered "GV-USB2" and "GV-USB2 Audio"; installed dll hash = built dll hash.
- Without a stick (04BB:0532 not present): `ffmpeg -list_devices` shows both devices,
  `-list_options` gives the four video formats and 48 kHz 16-bit stereo, so the new DLL
  loads and its filters are created. `gvusb2-capture --help` shows `--audio-lock`.
- `AudioLock` is not set: the lock is off. Nothing captured: still no measurement.

### Follow-up - "It's is plugged in. Feel free to use the ripper windows station and do autonomous testing, via CLI in the background." / "commit and push findings" (2026-12-26 to 27): the lock measured on a stick

- Stick 04BB:0532 on the Windows workstation, driver = the `av-lock` build of 9bd0e87
  installed the day before. Source: DeckLink Intensity Pro 4K analog out (ffmpeg
  decklink output) into composite and line in. Pattern: flash + beep every 2 s, 997 Hz
  tone. Capture: ffmpeg dshow with Vrecord's flags, and `gvusb2-capture --mkv`.
  Rig, tools and every report: dev-notes/av-lock. The test programs were built as single
  exes in the session's temp folder; nothing was added to the build folder.
- Lock off: -22.63 to -22.77 ppm in five runs (PAL 20 min: -22.66 ppm, -81.6 ms/hour;
  NTSC 10 min: -22.77 ppm), no frame and no audio lost. The 10 December driver gives the
  same, so the time stamp changes moved nothing.
- Lock on, short runs: "locked" at 23 s; flash against beep within 0.29 ms (resample,
  150 s), 0.07 ms (slip, 75 s), 0.08 ms (`gvusb2-capture`, resample, 75 s).
- Lock on, long runs (26 December, 01:13 to 03:52):
  - PAL slip 20 min: +0.05 ppm, within 0.32 ms, 1412 slips, 2 frames missing. Each slip
    is audible on a tone.
  - PAL resample 60 min: **failed.** 50 losses of audio from 107 s on, 1.99 s in all;
    one burst of 0.62 s was taken as a resync; the file ends 620.8 ms out.
  - NTSC resample 30 min: 0.56 s lost at 369 to 374 s, repaired, ends in sync.
  - `gvusb2-capture` PAL resample 10 min: 10 losses, about 0.25 s, repaired.
  - The audio is missing at the USB callback (byte count), `iso_err=0 overruns=0`.
- Looked for the cause, did not find it:
  - Library with one record per transfer callback (callback-timing.patch): callbacks
    0.05 ms median, no mutex wait. USB completions on this PC pause 20 to 40 ms about
    once a second in every mode, also with no playout; 69 ms once.
  - A/B of 8 against 32 audio transfers in flight, 3 x 10 min each, `gvusb2-capture`
    resample: no audio lost in any of the six, so the "64 ms of audio transfers is too
    few" idea is neither shown nor ruled out.
  - A run with 3 and 5 transfers in flight and the `stamp-dump` run were cut off when the
    session's server restarted: no results.
- Start offset: two groups by how long the video took to start (15 to 32 ms: audio
  -9.7 to -23.5 ms; 703 to 765 ms: +12.3 to +24.4 ms), lock on or off, old driver too.
- Code in this commit, from what the runs showed. Built and tested offline (MSYS2 gcc
  16.2: test-avlock, test-audio-lock, test-assembler pass; gvusb2-capture.c and the six
  DirectShow files pass `-fsyntax-only`). **Not built into the installed driver and not
  measured on the stick:**
  - filter.cpp/.h: both pins anchor their first sample to its bus time; samples before
    the stream's time zero are dropped and counted (`before_start`).
  - audio.c, gvusb2.h: with the lock on, a chunk carries the bus time of its own last
    sample (it had the input chunk's). New check in tests/test-audio-lock.c.
  - gvusb2-capture.c: the lock's state is read before the video stops (the end line
    always said "not locked").
- Docs: AV-LOCK.md (state line, "On a stick", still to do), WINDOWS-DRIVER.md 3 and 7,
  INSTALL-WINDOWS.md, README roadmap.
- Decision: the lock stays off by default and `av-lock` stays unmerged.
- `AudioLock` is not set after the tests. The installed driver is still the 9bd0e87
  build.

### Follow-up - "lets do both hardware is installed" (2026-12-27): the shallow-queue test, the start offset with the new driver

- Rebuilt in `L:\gvusb2-build` from 9465064 (MSYS2 UCRT64 gcc 16.2, ctest 3/3), installed
  (dll 8FD705B731CCE3E5...); backup of the 9bd0e87 build next to the install folder
  (`GV-USB2-Universal.backup-2026-12-25-9bd0e87`).
- Start offset with the bus-time anchoring, 8 starts: still two groups, -32 to -27 ms
  (video started in 15 to 32 ms) and +0.3 to +1.2 ms (718 to 734 ms).
- Queue test, the library alone, resample, PAL, 90 s each with 3 / 5 / 8 / 32 transfers
  in flight: nothing lost, but no natural pause over 20 ms occurred.
- Pauses put in (event thread held in an audio callback, once every 6 s): with 3 / 8 /
  32 in flight, pauses longer than the transfers in flight lost 27 to 267 ms each, with
  no packet flagged. Transfers queued after a stop, and the first round of every stream,
  start 5.3 ms apart with a short first packet (libusb's WinUSB fallback). With 8 in
  flight the first round lacks 38 ms: that is the start-offset spread.
- Changes in libgvusb2 (Windows only): first round of audio transfers not used; 16
  transfers in flight; `audgap.c` fills stops with silence and makes up short
  transfers (stats `holes`, `hole_frames`; driver log and `gvusb2-capture` end line);
  `tests/test-audgap.c` (model of the queue). Makefile and CMake list both.
- Built (ctest 4/4), installed (dll 306F07A48EA5E1C8..., exe C680A1D6AF63810B...),
  measured:
  - 10 starts, lock off: audio - video at the first flash -0.81 to +1.30 ms, PAL and
    NTSC, quick and slow; drift -22.49 to -22.76 ppm; no frame missing. 30 s with the
    final build: -0.81 ms.
  - Pauses of 50 to 500 ms put in, lock off: after each within -0.43 to +0.29 ms.
  - With resample: still 28 ms out after pauses of 200 and 300 ms (the fill arrives
    0.2 s after the gap; the lock reacts first). The lock stays off.
  - `hole_frames` 4 to 6 ms per capture comes from the stop of the capture, not the
    file.
- Found: the stick delivers left and right swapped since about 20:20, the old driver
  too. The levels follow the signals' analog paths (3.5 % gain difference), so it is
  after the ADC, in the stick. A libusb device reset and an I2S off/on did not change
  it. `avtest-run.ps1` now detects it and swaps back for the analysis. Unplugging the
  stick has not been tried.
- Not done: a long run with the changes; macOS/Linux (only the transfer count changes
  there; the non-Windows path was not compiled here, MinGW cannot); CI.
- Records: dev-notes/av-lock (section "2026-12-27"), `stops/`, `results/`. Docs:
  AV-LOCK.md, WINDOWS-DRIVER.md 3 and 7, README roadmap.

### Follow-up - "repluged, re-test, push the av-lock" (2026-12-27)

- After the unplug: three audio-only captures in the right order (beep left, tone
  right): the swap was a state of the stick, cleared by unplugging.
- Re-test with the 16-transfer build (8 DirectShow captures): the first in the right
  order, the next seven swapped. Start offset -0.72 to +1.27 ms in all eight.
- Built the same code with 8 transfers in a second folder (`L:\gvusb2-build\build-q8`,
  6 MB, `-DGVUSB2_AUD_TRANSFERS=8`), installed, asked for a second unplug: 8 captures,
  8 pauses of 30 to 500 ms put in (library alone, levels per chunk), one more capture:
  the right order throughout. Start offset -0.80 to +1.34 ms; after each pause within
  0.07 ms (59 holes filled, 1434 ms of silence).
- So 16 transfers in flight make the stick swap left and right (from the second
  capture on, until unplugged); the stops do not. Default back to 8 in `internal.h`,
  with the reason. Docs and notes changed to match.
- Final build (`L:\gvusb2-build\build`, ctest 4/4), installed (dll EECC7F75BABC9696...,
  exe CB2F0D4BC2102FCD...): three captures, right order, -0.11 to +0.36 ms, no frame
  missing.
- Push of `av-lock` to the local Forgejo (`local`) failed: the server answered ping and
  SSH, but its Forgejo port did not (twice, 20 s apart). Committed locally, 4 commits
  ahead of `local/av-lock` (9465064). Nothing to GitHub.

### Follow-up - "1/2" (2026-12-28)

Taken as: do both next steps (push when Forgejo is back; then CI, the lock against a
filled gap, an hour-long run).

- Forgejo was back: `av-lock` pushed (f1062a4). CI-only commit rebuilt on top with
  `audgap` and `test-audgap` in the workflow: run on the local runners passed.
- Hour, lock off, installed 82e398b, PAL: nothing lost (`holes=0`, 0 frames missing),
  -23.08 ppm, -83 ms by the end. Channels swapped from the start, although the capture
  before had them right: 8 transfers do not prevent the swap.
- The lock: a model case (test-audio-lock) showed a late fill is harmless and video
  frames lost in the same pause (no frame end, `seq` does not move) pull the lock off.
  avlock now counts them in (three arrivals in a row a whole number of periods late, up
  to 0.5 s). test-avlock: hold-up rows (300 ms: 165 ms worst before, 0.11 ms now).
  On the stick, pauses of 50 to 450 ms put in, lock on: within 0.26 ms, locked at the
  end; the previous avlock ended 192 ms out. Commit 36c72c5; CI on the four runners
  passed (Linux x86-64 with sanitizers, arm64, macOS Intel, Windows cross).
- During that test a 300 ms pause turned the swapped channels back mid-capture, and the
  next capture kept the order: the swap is a stick state a stop can change. Docs and
  the `internal.h` comment corrected (they blamed 16 transfers).
- Built and installed 36c72c5 (`L:\gvusb2-build\build`, ctest 4/4; dll 8F47E082A41DDD16...,
  exe DF8F48D4BC37789F...). Hour, lock on, PAL: locked after 23 s and throughout,
  flash to beep -0.03 to +0.18 ms, 0 frames missing, nothing lost.
- Docs: AV-LOCK.md (state, time filter, the stop paragraph, table rows, CI note, still
  to do), WINDOWS-DRIVER.md 3, README roadmap, dev-notes 2026-12-28 section and results.

### Follow-up - "Continue" (2026-12-28)

- Hour, lock on, NTSC, the PC in use (installed 36c72c5): locked after 24 s and
  throughout, flash to beep -0.64 to -0.61 ms (0.016 ms peak to peak), 0 frames
  missing, nothing lost, channels right. The load sampler recorded nothing: Windows'
  performance counters fail on this PC (c0000bb8); not repaired (would need
  `lodctr /R` as admin).
- The swap: the driver never switches the stick's I2S input off at stop. Tried the
  I2S input off before the transfers are cancelled (test builds only): 160 library
  start/stop cycles (8 and 16 transfers, both stops) and 16 DirectShow captures with
  16 transfers (both stops), all in the right order. Could not bring the swap on;
  the I2S-off stop costs ~128 ms of padding at the stop. Not adopted.
- Test build `L:\gvusb2-build\build-swap16` (6 MB) installed for the DirectShow test,
  then 36c72c5 reinstalled (dll 8F47E082A41DDD16...). The temporary source worktree on
  L: removed.
- Notes: dev-notes 2026-12-28 (NTSC hour, the swap tests), `swap/` (swaptest.c,
  swap-run.ps1), results; AV-LOCK.md and README updated.

### Follow-up - "Alright looks good, enable commit and push" (2026-12-28)

- Taken as: the audio lock on by default. Made the default on Windows only
  (`RESAMPLE`): measured there, and the stops are filled there; macOS and Linux keep it
  off until measured. libgvusb2 (`audio.c` AUD_LOCK_DEFAULT, set in
  `gvusb2_audio_init_state`), DirectShow (`AudioLock` absent = resample, 0 = off),
  `gvusb2-capture` (sets the lock only with `--audio-lock`). test-audio-lock checks the
  default per system.
- Built and installed (ctest 4/4; dll 7647F025417E0CCB..., exe A0B784505032554A...).
  On the stick: DirectShow with `AudioLock` absent -> resample, locked after 23 s;
  `AudioLock=0` -> off; `gvusb2-capture` without the flag -> resample, locked;
  `--audio-lock off` -> off. `AudioLock` left absent.
- Docs: AV-LOCK.md (state, default, how to set it), INSTALL-WINDOWS.md (on by default,
  how to turn it off), WINDOWS-DRIVER.md 7 and 8, README (signal, known limits with the
  channel swap, roadmap), gvusb2.h, gvusb2-capture --help.

### Follow-up - "Push it to GH, cleanup the branches into one main with updated docs let me see for approval before pushing publicly" (2026-12-28)

- Taken as: one main branch with the docs up to date, previewed on Forgejo; nothing to
  GitHub until approved.
- Branches before: Forgejo `master` 6d7a43b, `windows-port` b8d9d6a, `macos-port`
  b13466e, `release-prep` b13c3c9, `av-lock` 504dd6a; GitHub (private, default
  `master`) `master` 6d7a43b, `windows-port` b8d9d6a, `macos-port` b13466e. All of them
  are ancestors of `av-lock`: `master` fast-forwarded to it, nothing lost. The others
  deleted locally and on Forgejo (their tips above, all reachable from `master`).
  `vbi-frame-mode` (CI repo only, another session's work) left alone, not merged.
- Docs: WINDOWS-DRIVER.md and MACOS-DRIVER.md no longer name the branch they were
  written on.
- History, for the decision before publishing: the files are clean; old commits still
  have the user name in paths (3 commits), a LAN address (2) and two author e-mail
  addresses. Not rewritten (needs a yes).

### Follow-up - answers: approve master, history "harry@opcomedia.com / harrypm only", GPL v3, screenshot good, make public (2026-12-28)

- History rewritten with git-filter-repo 2.47.0 in a fresh clone: every author and
  committer `harrypm <harry@opcomedia.com>`; the 31 Co-Authored-By lines removed (asked:
  remove); the user name in paths -> `user` and the LAN address -> `LAN address` in 35
  old file versions. 52 commits, dates and subjects kept; the tip's tree is identical to
  the approved master (b6fc5b0). Scan of every file version and message afterwards:
  no user paths, LAN addresses, other e-mail addresses, host names or co-author lines.
  Old -> new commit IDs: `logs/commit-ids-before-2026-12-28.md`.
- Restore point before the rewrite (AI Notebook, restore-points): a zip of master and
  a bundle of the whole old history.
- Licence: GPL-3.0-or-later confirmed; the kernel driver stays GPL-2.0-or-later (a
  kernel module cannot be GPL-3-only; "or later" lets it be used under v3).

### Follow-up - GitHub: delete and recreate, public (2026-12-28)

- GitHub kept the old commits (from the old port branches) after a force-push, and they
  can still be opened by commit ID. Asked: delete and recreate the GitHub repository
  (it held only the code: no issues, PRs, releases, stars, forks, secrets or webhooks).
  Answer: recreate; new description "Open-source driver for the I-O DATA GV-USB2 analog
  video capture stick on Linux, Windows and macOS".
- Forgejo: rewritten master force-pushed (lease on the old tip), only `master` there.
- GitHub: repository deleted and created again (issues and projects on, wiki off, as
  before), `master` pushed, checked (53 commits, one author identity, no co-author lines,
  an old commit ID not found, 0 Actions runs: there are no workflows), then made public.
  Without a login: the page, the raw README, the hero image and `git ls-remote` work;
  GitHub detects GPL-3.0.
- VBI frame mode (question): no record of a test on a stick. The code is on the CI copy
  `vbi-frame-mode` (macOS build check passed); it is not in master, so `--vbi` is not in
  the published driver.

### Follow-up - "Lets test the VBI mode I am feeding a signal with VBI" (2026-12-29)

- The VBI frame mode (branch `vbi-frame-mode` on the CI repository, not in master) built
  on its own and tested on the stick with a PAL test-card source carrying VITC and WSS,
  composite input. Works on all three Windows paths: `gvusb2-capture --vbi` (raw),
  `--mkv --vbi` as Vrecord runs it, and DirectShow 720x608. VITC decoded on every frame
  (own decoder and ffmpeg `readvitc` agree), counting up by one frame per frame, on
  lines 19/21 and 332/334 with the right field marks; WSS on line 23 (row 32); the PAL
  insertion test signals on lines 17/18/330/331: the line numbers hold. 0 frames dropped
  or partial. The probe's "does NOT work" verdict comes from a lines-per-field estimate
  with a too-tight tolerance (302.8 against 304, tolerance 1.0).
- Not tested: NTSC 720x512, S-Video, the Linux kernel driver's VBI mode, macOS.
- NTSC ("switched"): the same source in NTSC. Probe verdict WORKS (720x512, 256.4
  lines/field). VITC on lines 14/16 and 277/279 (the standard NTSC lines), decoded on
  every frame with drop-frame counting, on the raw, Matroska and DirectShow 720x512
  paths; ffmpeg `readvitc` agrees. No closed captions from this source, so line 21 is
  not checked yet.
- Decided: 1.0.0 is released without VBI; VBI follows in 1.1.0 after merging the branch
  onto the current code and testing the Linux driver.

### Follow-up - "Make a v1.0.0 release with the current code and setup info" (2026-12-29)

- Versions to 1.0.0: CMakeLists.txt (was 0.2.0), macOS MARKETING_VERSION (0.2.0), the
  Linux DKMS package (0.1.0; `setup-linux.sh` removes every older DKMS version and its
  /usr/src folder before adding the new one, checked). LINUX-DRIVER.md: gvusb2.c changed
  only in its licence lines since it was declared stable as 0.1.0.
- Asked: include a prebuilt Windows zip? Answer: yes. Added
  `scripts/windows/package-windows.ps1` (build folder -> zip with the two programs, the
  installer, `packaging/windows/README.txt` with the setup steps, LICENSE, the libusb
  licence `packaging/windows/COPYING.libusb` and SHA256SUMS.txt). The libusb 1.0.30
  source goes on the release page as well (LGPL source for the static libusb).
- `install-windows.ps1`: without `-Build` it uses its own folder when the DLL is next to
  it (the zip) and `.\build` otherwise; it unblocks the copied files (the "downloaded"
  mark Windows puts on files extracted from a downloaded zip).
- Docs: README (download, Windows install from the zip, VBI planned for 1.1.0,
  packaging roadmap), INSTALL-WINDOWS.md (Step 2 "download or build", install and check
  from the extracted folder, update), CHANGELOG.md, docs/releases/v1.0.0.md (release
  notes with the setup per system).
- Check build: ctest 4/4; the zip from the dry run holds the expected 7 files.
- Released: commit `Release 1.0.0`, annotated tag `v1.0.0`, pushed to Forgejo and
  GitHub; GitHub release "GV-USB2-Universal 1.0.0" with
  `GV-USB2-Universal-1.0.0-windows-x64.zip` (sha256 b87b8209...),
  `libusb-1.0.30.tar.bz2` (fea36f34..., the tarball `build-libusb.sh` checks) and
  `SHA256SUMS.txt`; notes from docs/releases/v1.0.0.md. No GitHub Actions run (no
  workflows).
- The zip was built from a clean export of the release commit (fresh patched libusb,
  Release, ctest 4/4) and tested on the stick: extracted, marked as downloaded, installed
  with Windows PowerShell 5.1 from its own folder (files identical, mark removed,
  `-Check` ok), 30 s DirectShow capture in NTSC with the audio lock locked after 20 s.
  The files downloaded from the release afterwards are byte-identical; the source
  tarball keeps `setup-linux.sh` executable.
- CI on the local runners (release commit + the CI-only workflow): linux-x86_64,
  windows-cross and macos-intel passed; linux-arm64 was still queued at release time.

## 2026-12-29: VBI frame mode merged onto the current code, docs

- Input: "I see no VBI in Vrecord so lets get that working here locally for me to visually
  see"; then "Scopes view in panel mode does not have IMX heights, add new examples to the
  readme" (two Vrecord screenshots); "add this to the docs also" (a 15 s PAL recording);
  "scopes panel looks good, commit and push".
- Vrecord 1.3.0 offers the GV-USB2 VBI sizes; the released driver did not have them. The
  VBI branch was on the history before the rewrite and on code without the audio lock:
  its code commit was cherry-picked onto master. Conflicts in CMakeLists.txt, Makefile and
  `gvusb2-capture.c` were resolved keeping both sides; `--vbi` got its own option code
  (17; 16 is `--audio-lock`); the two new files got SPDX GPL-3.0-or-later; the probe's
  lines-per-field tolerance became 2 lines (it estimated 302.8 against 304 in PAL while
  the frame's bottom rows matched the plain frame's and VITC read on every frame).
- Windows build (MSYS2 UCRT64): no warnings, ctest 5/5 (assembler, avlock, audio-lock,
  audgap, vbi). Installed on the test PC (NTSC source): plain DirectShow capture with the
  audio lock locked; DirectShow 720x512 with audio: VBI mode on, 299 frames with 299
  distinct VITC timecodes; `gvusb2-capture --vbi --mkv`: 0 dropped. Seen in Vrecord: the
  VBI strip above the picture in PAL (720x608) and NTSC (720x512).
- Docs: README "VBI lines" (what it delivers, per system, tested / not tested; two
  Vrecord pictures cropped to the input preview; the PAL recording
  `docs/images/vrecord-gv-usb2-vbi-pal.mp4`, 720x608 H.264 + AAC, readvitc reads a
  timecode from each of its 371 frames), Known limits, Roadmap; CHANGELOG Unreleased
  (1.1.0).
- Vrecord (separate repository): its scopes now read the VBI rows the preview shows.