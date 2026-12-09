// SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause
//
// gvusb2-dshow: logging, media type helpers, settings.
#include "dshow-common.h"

#include <shlobj.h>

#include <cstdarg>
#include <cstdio>
#include <mutex>

namespace gv {

HMODULE g_module = nullptr;
std::atomic<long> g_objects{0};
std::atomic<long> g_locks{0};

// ---------------------------------------------------------------- log

static std::mutex g_log_mutex;

static bool log_path(wchar_t *out, size_t n)
{
    wchar_t *base = nullptr;

    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &base)))
        return false;
    _snwprintf(out, n, L"%ls\\GV-USB2-Universal", base);
    out[n - 1] = 0;
    CoTaskMemFree(base);
    CreateDirectoryW(out, nullptr);
    wcsncat(out, L"\\gvusb2-dshow.log", n - wcslen(out) - 1);
    return true;
}

void log(const char *fmt, ...)
{
    char msg[1024];
    char line[1200];
    SYSTEMTIME t;
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    GetLocalTime(&t);
    snprintf(line, sizeof(line), "%04u-%02u-%02u %02u:%02u:%02u.%03u [%lu] %s\r\n",
             t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond,
             t.wMilliseconds, (unsigned long)GetCurrentProcessId(), msg);
    OutputDebugStringA(line);

    std::lock_guard<std::mutex> lock(g_log_mutex);
    static wchar_t path[MAX_PATH];
    static bool have_path = false;
    if (!have_path) {
        if (!log_path(path, MAX_PATH))
            return;
        have_path = true;
        // keep it bounded: one previous generation
        WIN32_FILE_ATTRIBUTE_DATA a;
        if (GetFileAttributesExW(path, GetFileExInfoStandard, &a) &&
            (a.nFileSizeHigh || a.nFileSizeLow > 2u * 1024u * 1024u)) {
            wchar_t old[MAX_PATH];
            _snwprintf(old, MAX_PATH, L"%ls.old", path);
            old[MAX_PATH - 1] = 0;
            MoveFileExW(path, old, MOVEFILE_REPLACE_EXISTING);
        }
    }
    HANDLE h = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return;
    DWORD w;
    WriteFile(h, line, (DWORD)strlen(line), &w, nullptr);
    CloseHandle(h);
}

// --------------------------------------------------------- media types

void freeMediaType(AM_MEDIA_TYPE &mt)
{
    if (mt.cbFormat && mt.pbFormat)
        CoTaskMemFree(mt.pbFormat);
    mt.cbFormat = 0;
    mt.pbFormat = nullptr;
    if (mt.pUnk) {
        mt.pUnk->Release();
        mt.pUnk = nullptr;
    }
}

void deleteMediaType(AM_MEDIA_TYPE *pmt)
{
    if (!pmt)
        return;
    freeMediaType(*pmt);
    CoTaskMemFree(pmt);
}

HRESULT copyMediaType(AM_MEDIA_TYPE *dst, const AM_MEDIA_TYPE *src)
{
    *dst = *src;
    if (src->cbFormat && src->pbFormat) {
        dst->pbFormat = static_cast<BYTE *>(CoTaskMemAlloc(src->cbFormat));
        if (!dst->pbFormat) {
            dst->cbFormat = 0;
            dst->pUnk = nullptr;
            return E_OUTOFMEMORY;
        }
        memcpy(dst->pbFormat, src->pbFormat, src->cbFormat);
    } else {
        dst->cbFormat = 0;
        dst->pbFormat = nullptr;
    }
    if (dst->pUnk)
        dst->pUnk->AddRef();
    return S_OK;
}

AM_MEDIA_TYPE *createMediaType(const AM_MEDIA_TYPE *src)
{
    auto *p = static_cast<AM_MEDIA_TYPE *>(CoTaskMemAlloc(sizeof(AM_MEDIA_TYPE)));
    if (!p)
        return nullptr;
    if (FAILED(copyMediaType(p, src))) {
        CoTaskMemFree(p);
        return nullptr;
    }
    return p;
}

// ----------------------------------------------------------- settings

DWORD readSetting(const wchar_t *name, DWORD fallback)
{
    DWORD v = 0, size = sizeof(v), type = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, GVUSB2_REG_KEY, name, RRF_RT_REG_DWORD, &type,
                     &v, &size) == ERROR_SUCCESS)
        return v;
    return fallback;
}

void writeSetting(const wchar_t *name, DWORD value)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, GVUSB2_REG_KEY, 0, nullptr, 0, KEY_SET_VALUE,
                        nullptr, &k, nullptr) != ERROR_SUCCESS)
        return;
    RegSetValueExW(k, name, 0, REG_DWORD, reinterpret_cast<const BYTE *>(&value),
                   sizeof(value));
    RegCloseKey(k);
}

}  // namespace gv
