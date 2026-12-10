# GV-USB2 level calibration (2026-12-09)

Why: VrecordQt6's new waveform monitor showed EBU 100% bars with white at
108 IRE. That reading was harrypm's manual controls (brightness -15,
contrast 117), set while the levels were uncalibrated; at the real defaults
the stick was 1-3 % off on PAL, and NTSC left the 7.5 IRE setup in the
picture (black at code 34). harrypm chose: the driver outputs Rec. 601
16-235, so the scopes and the recordings are both right.

Rig: Intensity Pro 4K analog out -> GV-USB2 Composite. Patterns played with
ffmpeg's decklink output: black (Y 16), 50 % grey (Y 125.07), white (Y 235),
`pal75bars` / `pal100bars` (EBU, 8 bars, white 100 % in both), PAL 720x576
tff and NTSC 720x486 bff. The Intensity puts 7.5 IRE setup on NTSC.

- `calib.sh OUT [pal|ntsc|both]` - captures through the DirectShow driver
  (ffmpeg dshow, what VrecordQt6 gets).
- `calib-tool.sh OUT pal|ntsc [gvusb2-capture options]` - captures with
  libgvusb2 directly, so decoder registers can be tried
  (`--tw REG=VAL`, `--contrast`, `--brightness` ...).
- `calib.py OUT` - mean Y / Cb / Cr per patch (last 12 frames), against
  Rec. 601, the luma gain / offset and the chroma gain.

## Result

| | before (0x00 / 0x64 / 0x80, CNTRL1 0xcc) | after (calibrated) |
|---|---|---|
| PAL black / grey / white | 15.4 / 123.4 / 231.5 | 16.5 / 125.4 / 234.7 |
| PAL bars | Y up to 3.5 codes low, chroma U +1.9 %, V +3.5 % | Y within 0.8 code, Cb / Cr within ~1 code |
| NTSC black / grey / white | 33.9 / 135.0 / 236.5 (setup in the picture, gain 0.925) | 16.1 / 125.3 / 235.4 |
| NTSC bars | Y up to 16 codes off, chroma -5 % | Y within 0.9 code, chroma within ~2 codes |

Calibrated registers (libgvusb2 `core.c`, `cal_pal` / `cal_ntsc`):

| | brightness | contrast | SAT_U | SAT_V | CNTRL1 |
|---|---|---|---|---|---|
| PAL | +1 | 101 | 126 | 124 | 0xcc |
| NTSC | +1 | 108 | 137 | 134 | 0xdc (SET7: 7.5 IRE setup removed) |

The procamp controls are trims around these (brightness / hue 128, contrast
100, saturation 128 = calibrated); a standard change, also a running capture
switching live, writes the new standard's registers with the same trims.
`SET7` only offsets (white dropped 236 -> 218 with it), the contrast restores
the gain. An NTSC source without setup (NTSC-J) reads 7.5 IRE dark.

`results/`: 1 = the old defaults through DirectShow; 2 = NTSC with SET7
only; 3 = first trims; 4 = the final registers (gvusb2-capture);
5 = the calibrated driver through DirectShow at default controls.

Found on the way (VrecordQt6 + ffmpeg-ma patch 0102): a PAL/NTSC change on
the very first samples of a capture (the source switching while it starts)
left ffmpeg's decoder at the old size, refusing every packet; every video
packet after a change now carries the size.
