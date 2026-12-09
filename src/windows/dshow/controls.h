// SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause
//
// gvusb2-dshow: device controls and signal status shared between processes.
//
// The stick is owned by one process at a time (the one capturing), but
// applications read and set controls from their own copy of the filter in
// their own process (VrecordQt6's Device controls panel, AMCap, a property
// page). That copy must never open the stick - it would take it away from
// the capture, or keep the capture from starting. So:
//
//   controls  HKCU\Software\GV-USB2-Universal\Controls (DWORD per control):
//             written by IAMVideoProcAmp::Set in any process; the capturing
//             process applies changes within 200 ms (its pin monitor), and
//             at every stream start. Persistent: they survive restarts.
//   input     HKCU\Software\GV-USB2-Universal, value Input (DWORD,
//             0 composite, 1 S-Video): one device with two inputs, as on
//             Linux (V4L2 inputs). Set by
//             IAMCrossbar::Route in any process; used at every open and
//             switched live by the capturing process (within 200 ms).
//   status    HKCU\Software\GV-USB2-Universal\Status (one REG_BINARY, so a
//             reader never sees half an update): the capturing process's
//             monitor publishes the standard it captures and the decoder's
//             lock / 50 Hz state every 200 ms, and once more when it stops.
//             Readers treat it as current for 3 s after the last update.
#pragma once

#include "dshow-common.h"
#include "gvusb2.h"

namespace gv {

// IAMVideoProcAmp properties (VideoProcAmp_Brightness .. _Sharpness = 0..4)
struct ControlInfo {
    long prop;
    const wchar_t *name;   // registry value name
    long min, max, step, def;
};
constexpr int kControlCount = 5;
const ControlInfo &controlInfo(int index);   // index == prop
const ControlInfo *findControl(long prop);

struct ControlValues {
    long v[kControlCount];
    bool operator==(const ControlValues &o) const;
};

ControlValues loadControls();          // saved values, defaults where none
void saveControl(long prop, long value);
// write the values to the decoder; with 'previous', only those that differ
void applyControls(gvusb2_ctx *ctx, const ControlValues &values,
                   const ControlValues *previous);

// the input chosen for every application (IAMCrossbar)
gvusb2_input loadInput();
void saveInput(gvusb2_input input);
const char *inputName(gvusb2_input input);

struct SignalStatus {
    ULONGLONG tick;      // GetTickCount64 at the update
    DWORD pid;           // the process that wrote it
    DWORD streaming;     // 1 while that process captures video
    DWORD standard;      // gvusb2_standard captured (or last captured)
    DWORD present;       // video on the input
    DWORD locked;        // H + V lock
    DWORD is50hz;        // 50 Hz source detected (meaningful when locked)
    DWORD raw;           // TW9910 STATUS1
};

void publishStatus(const SignalStatus &s);
// the last status if updated within maxAgeMs; false otherwise
bool readStatus(SignalStatus *out, ULONGLONG maxAgeMs = 3000);

}  // namespace gv
