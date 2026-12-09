// SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause
//
// gvusb2-dshow: DirectShow capture source filters for the I-O DATA GV-USB2
// (shared declarations).
//
// The DLL registers two capture devices that any DirectShow application
// (ffmpeg -f dshow, VrecordQt6's UVC mode, OBS, AmaRecTV ...) lists:
//
//   "GV-USB2"             video (CLSID_GVUSB2Video), one device with two
//                         inputs, Composite and S-Video, as on Linux: the
//                         input is chosen through IAMCrossbar and saved for
//                         every application (controls.h)
//   "GV-USB2 Audio"       stereo line input, PCM 48 kHz 16-bit
//                         (CLSID_GVUSB2Audio)
//
// (Up to 2026-12-08 each input was a device of its own, "GV-USB2 Composite"
// and "GV-USB2 S-Video"; registering removes the S-Video one.)
//
// Each filter drives the stick in-process through libgvusb2 (libusb over
// libusbK on Interface 0 and libusbK or WinUSB on Interface 2); a video and
// an audio filter in the same process share one open device (session.h).
#pragma once

#include <windows.h>
#include <dshow.h>
#include <dvdmedia.h>

#include <atomic>
#include <cstdint>

// {045009BC-8E03-494A-BC1A-7169E84DC60D}
static const CLSID CLSID_GVUSB2Video = {
    0x045009bc, 0x8e03, 0x494a, {0xbc, 0x1a, 0x71, 0x69, 0xe8, 0x4d, 0xc6, 0x0d}};
// {25D89FD6-6583-48B2-9DBA-5E81BA2B4681}
static const CLSID CLSID_GVUSB2Audio = {
    0x25d89fd6, 0x6583, 0x48b2, {0x9d, 0xba, 0x5e, 0x81, 0xba, 0x2b, 0x46, 0x81}};

// instance key names under the capture categories
#define GVUSB2_INST_VIDEO     L"{045009BC-8E03-494A-BC1A-7169E84DC60D}"
#define GVUSB2_INST_AUDIO     L"{25D89FD6-6583-48B2-9DBA-5E81BA2B4681}"
// the former "GV-USB2 S-Video" device: removed when registering
#define GVUSB2_INST_OLD_SVIDEO L"{616DAB4B-4E50-43CE-87FE-9A03B5948D22}"

#define GVUSB2_NAME_VIDEO     L"GV-USB2"
#define GVUSB2_NAME_AUDIO     L"GV-USB2 Audio"

// our own settings / state
#define GVUSB2_REG_KEY        L"Software\\GV-USB2-Universal"

namespace gv {

extern HMODULE g_module;
extern std::atomic<long> g_objects;   // live COM objects (DllCanUnloadNow)
extern std::atomic<long> g_locks;     // IClassFactory::LockServer

// %LOCALAPPDATA%\GV-USB2-Universal\gvusb2-dshow.log (+ OutputDebugString)
void log(const char *fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;

// AM_MEDIA_TYPE helpers (the usual FreeMediaType / CopyMediaType of the
// DirectShow base classes, which this DLL does not use)
void freeMediaType(AM_MEDIA_TYPE &mt);
void deleteMediaType(AM_MEDIA_TYPE *pmt);
HRESULT copyMediaType(AM_MEDIA_TYPE *dst, const AM_MEDIA_TYPE *src);
AM_MEDIA_TYPE *createMediaType(const AM_MEDIA_TYPE *src);   // CoTaskMem

// DWORD settings under HKCU\Software\GV-USB2-Universal
DWORD readSetting(const wchar_t *name, DWORD fallback);
void writeSetting(const wchar_t *name, DWORD value);

}  // namespace gv
