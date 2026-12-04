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
