// SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause
//
// gvusb2-dshow: device controls and signal status (see controls.h).
#include "controls.h"

#include <cstring>

namespace gv {

// Ranges as DirectShow applications expect them: brightness and hue are
// signed around 0, contrast is gain x 100 (100 = unity, measured
// 2026-12-08: 0x80 clips white), saturation 128 = unity.
static const ControlInfo kControls[kControlCount] = {
    {VideoProcAmp_Brightness, L"Brightness", -128, 127, 1, 0},
    {VideoProcAmp_Contrast, L"Contrast", 0, 255, 1, 100},
    {VideoProcAmp_Hue, L"Hue", -128, 127, 1, 0},
    {VideoProcAmp_Saturation, L"Saturation", 0, 255, 1, 128},
    {VideoProcAmp_Sharpness, L"Sharpness", 0, 15, 1, 0},
};

static const wchar_t kControlsKey[] = GVUSB2_REG_KEY L"\\Controls";
static const wchar_t kStatusKey[] = GVUSB2_REG_KEY L"\\Status";

const ControlInfo &controlInfo(int index)
{
    return kControls[index];
}

const ControlInfo *findControl(long prop)
{
    for (const ControlInfo &c : kControls)
        if (c.prop == prop)
            return &c;
    return nullptr;
}

bool ControlValues::operator==(const ControlValues &o) const
{
    return memcmp(v, o.v, sizeof(v)) == 0;
}

gvusb2_input loadInput()
{
    return readSetting(L"Input", 0) == 1 ? GVUSB2_SVIDEO : GVUSB2_COMPOSITE;
}

void saveInput(gvusb2_input input)
{
    writeSetting(L"Input", input == GVUSB2_SVIDEO ? 1 : 0);
}

const char *inputName(gvusb2_input input)
{
    return input == GVUSB2_SVIDEO ? "S-Video" : "Composite";
}

ControlValues loadControls()
{
    ControlValues values;
    for (int i = 0; i < kControlCount; i++) {
        const ControlInfo &c = kControls[i];
        DWORD raw = 0, size = sizeof(raw);
        long value = c.def;
        if (RegGetValueW(HKEY_CURRENT_USER, kControlsKey, c.name, RRF_RT_REG_DWORD, nullptr, &raw,
                         &size) == ERROR_SUCCESS) {
            value = (long)(LONG)raw;   // stored signed
            if (value < c.min || value > c.max)
                value = c.def;
        }
        values.v[i] = value;
    }
    return values;
}

void saveControl(long prop, long value)
{
    const ControlInfo *c = findControl(prop);
    if (!c)
        return;
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kControlsKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr,
                        &k, nullptr) != ERROR_SUCCESS)
        return;
    const DWORD raw = (DWORD)(LONG)value;
    RegSetValueExW(k, c->name, 0, REG_DWORD, reinterpret_cast<const BYTE *>(&raw), sizeof(raw));
    RegCloseKey(k);
}

void applyControls(gvusb2_ctx *ctx, const ControlValues &values, const ControlValues *previous)
{
    for (int i = 0; i < kControlCount; i++) {
        if (previous && previous->v[i] == values.v[i])
            continue;
        const long v = values.v[i];
        int r = GVUSB2_OK;
        switch (kControls[i].prop) {
        case VideoProcAmp_Brightness: r = gvusb2_set_brightness(ctx, (int)v + 128); break;
        case VideoProcAmp_Contrast:   r = gvusb2_set_contrast(ctx, (int)v); break;
        case VideoProcAmp_Hue:        r = gvusb2_set_hue(ctx, (int)v + 128); break;
        case VideoProcAmp_Saturation: r = gvusb2_set_saturation(ctx, (int)v); break;
        case VideoProcAmp_Sharpness:  r = gvusb2_set_sharpness(ctx, (int)v); break;
        default: break;
        }
        if (r)
            log("control %ls = %ld: %s", kControls[i].name, v, gvusb2_strerror(r));
        else if (previous)
            log("control %ls = %ld", kControls[i].name, v);
    }
}

void publishStatus(const SignalStatus &s)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kStatusKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k,
                        nullptr) != ERROR_SUCCESS)
        return;
    RegSetValueExW(k, L"Signal", 0, REG_BINARY, reinterpret_cast<const BYTE *>(&s), sizeof(s));
    RegCloseKey(k);
}

// false only when the process is known to be gone (no access: alive)
static bool processAlive(DWORD pid)
{
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
    if (!h)
        return GetLastError() != ERROR_INVALID_PARAMETER;   // no such process
    const bool alive = WaitForSingleObject(h, 0) == WAIT_TIMEOUT;
    CloseHandle(h);
    return alive;
}

bool readStatus(SignalStatus *out, ULONGLONG maxAgeMs)
{
    SignalStatus s{};
    DWORD size = sizeof(s);
    if (RegGetValueW(HKEY_CURRENT_USER, kStatusKey, L"Signal", RRF_RT_REG_BINARY, nullptr, &s,
                     &size) != ERROR_SUCCESS ||
        size != sizeof(s))
        return false;
    const ULONGLONG now = GetTickCount64();
    if (s.tick > now || now - s.tick > maxAgeMs)
        return false;
    // a capture its application killed (VrecordQt6 stops a preview that
    // way) never publishes its stop: it is not capturing any more. Seen
    // 2026-12-09: for 3 s it kept put_TVFormat refusing and the panel
    // comparing the source with the killed capture's standard, which
    // restarted a preview that was already opening in the right one
    if (s.streaming && s.pid != GetCurrentProcessId() && !processAlive(s.pid))
        s.streaming = 0;
    *out = s;
    return true;
}

}  // namespace gv
