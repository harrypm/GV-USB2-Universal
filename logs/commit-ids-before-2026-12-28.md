# Commit IDs before the history rewrite of 2026-12-28

Before the repository went public its history was rewritten: one author identity for
every commit, the co-author lines removed, and personal paths and a LAN address taken
out of old file versions (the files at the tip are byte for byte the same). That gave
every commit a new ID. The logs and notes written before quote the old ones; this table
maps them.

| Old | New | Subject |
|---|---|---|
| 574fe9f | 7b05717 | docs: the driver docs no longer name the branch they were written on; log |
| 504dd6a | 786440e | Audio lock on by default on Windows |
| ec304d9 | d1493df | av-lock notes: an hour in NTSC with the lock on; the swap would not come |
| 7977d8f | 116497a | av-lock notes: an hour each way, the lock against lost frames, the swap again |
| 36c72c5 | 5063e65 | avlock: count in the video frames lost while the host held the stream up |
| f1062a4 | cf08d2c | av-lock notes: after unplugging - 16 transfers cause the swap, 8 kept |
| 82e398b | dfc1212 | libgvusb2 audio: back to 8 transfers - 16 made the stick swap left and right |
| ae40ce2 | 4c50032 | av-lock notes: where the audio went, the start offset, the channel swap |
| 8d250e2 | c311e03 | libgvusb2 audio (Windows): fill the stream's stops, skip the first round, 16 transfers |
| 9465064 | b1426fe | av-lock: measured on a stick - holds 0.3 ms, fails the long runs |
| cbfb66f | e377f80 | dshow, libgvusb2, gvusb2-capture: three faults the hardware runs showed |
| 9bd0e87 | 1bcb9a3 | logs: Windows build of av-lock with the documented toolchain, installed for the hardware test |
| a1f945e | 051acd3 | AV-LOCK.md, log: where the offline tests ran (Linux, macOS, Windows cross-build) |
| 7b5a28a | 78b0888 | libgvusb2: bus time stamps for frames and audio; the audio lock in the capture paths |
| 330af24 | fced68e | AV-LOCK.md, log: results on the Linux runners (x86-64 with sanitizers, arm64) |
| a1aafe5 | 69a7b3c | avlock: audio locked to the video clock, with a clock simulation |
| b13c3c9 | 5daf029 | README: blank line before Status |
| 0dde40a | 3e02968 | README: Vrecord screenshot at the top; licence and credits in sub-docs |
| 6d948b7 | 030ab10 | Top-level context. |
| 3285ab5 | 8edbf99 | Release cleanup: GPL-3.0-or-later, install guides, personal paths removed |
| 8b1f252 | 3a9227a | README for release: status per system, Vrecord Qt6 as the capture app; LICENSE.gpl |
| b13466e | 55b4cce | logs: commit and push record for the direct input and device controls |
| 2fa7e02 | 4801e6c | docs: direct capture for recorders and shared controls on macOS |
| 0004ffb | 987ccba | gvusb2-capture: live Matroska stream, --list / --detect, shared device controls |
| c25b84d | b9ca347 | libgvusb2: count sticks without opening one; macOS busy-device error |
| 8e7713b | 50aedfb | logs: commit and push record for the macOS port |
| 7668eee | b1482cc | docs: macOS driver notes and install guide, session log |
| 9a19977 | a8c393d | macOS port: Makefile build, CMIO camera extension, app and test tools |
| 3244888 | b2c7a87 | gvusb2-capture: exact --frames limit |
| b8d9d6a | 42f94f6 | logs: commit and push record for the scopes and level calibration |
| 2ec0b8e | a0fa3bb | libgvusb2: Rec. 601 levels (16-235) at default controls, per standard |
| 5ff2c84 | faa0ac2 | docs: Windows install guide and driver notes, switch timing tests, session log |
| 0f3abc1 | f03da87 | Windows port: DirectShow capture filters on libusbK/WinUSB, live PAL/NTSC switch |
| 6d7a43b | 067de9c | docs: NTSC test results; signal status is frozen between streams |
| 371a8d6 | cbb1b44 | gvusb2: deliver whole frames only (fixes one-field frames at stream start) |
| 59fb312 | 9dff14f | Final inspection: fix installer unload/in-use logic, record measurements |
| 73d7103 | 879f66e | docs: technical description of the Linux driver; correct protocol notes |
| a2cad7e | cce3c16 | Linux install guide and autosetup script |
| 626d429 | dfeb1f5 | gvusb2: declare the Linux native driver stable; gate debug sysfs |
| 544a549 | 687f803 | gvusb2: ALSA audio capture in the native driver; top-field-first |
| 9a50264 | fd11d61 | gvusb2: report fresh signal status after an input switch |
| edc20b0 | d86402e | Native V4L2 driver; fix PAL bridge V window (480 -> 576 lines) |
| 063dbcf | fb7ef02 | Fix NTSC capture; auto-detect and follow the video standard |
| 3f965b8 | d207415 | Robustness: delivery thread, unplug detection, signal status, exact rates, tests |
| 3284b2a | d26da82 | Cleanup pass: dedupe webcam sinks, fix CLI/sink/colour bugs, sturdier streaming |
| 6c18588 | b315381 | PAL mode profile + native-device state: functioning, not production ready |
| 2883cc0 | a46fb4c | sdt-watch diagnostic + wire-rate proof + kernel-state/std-transition tests |
| 072ae03 | 1fe571d | hybrid capture path: kernel driver (full 576-line PAL) + userspace sink |
| 237db8b | 0973fa3 | akvcam integration: ONE device with native 6-mode SD format menu + frame-atomic mmap sink |
| b94aa13 | 93f6d4a | PAL line-count investigation: eliminated all register/USB causes; tail-black stands |
| 8792601 | d5a18af | PAL output: broadcast-black tail for undelivered lines; stop tracking built binaries |
| bb3fe50 | 957375f | Linux userspace driver: working PAL capture with correct colour + webcam path + diagnostics |
