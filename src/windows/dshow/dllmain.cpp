// SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause
//
// gvusb2-dshow: COM server plumbing and registration.
//
// regsvr32 gvusb2-dshow.dll            register (all users when run elevated,
//                                      else for the current user only)
// regsvr32 /u gvusb2-dshow.dll         unregister (both scopes it can reach)
// regsvr32 /n /i:user gvusb2-dshow.dll    force per-user
// regsvr32 /n /i:machine gvusb2-dshow.dll force all users (needs elevation)
//
// What is written (under HKCU or HKLM \Software\Classes):
//   CLSID\{video}\InprocServer32 = <this DLL>, ThreadingModel Both
//   CLSID\{audio}\InprocServer32 = <this DLL>, ThreadingModel Both
//   CLSID\{VideoInputDeviceCategory}\Instance\{video}   "GV-USB2"
//   CLSID\{AudioInputDeviceCategory}\Instance\{audio}   "GV-USB2 Audio"
// each instance with FriendlyName, CLSID and FilterData (when quartz offers
// IAMFilterData). The video device's input (Composite / S-Video) is a
// setting chosen through IAMCrossbar, not a device: the former
// "GV-USB2 S-Video" instance ({svideo}) is deleted on register and
// unregister, and the former "GV-USB2 Composite" one is renamed.
#include "filter.h"

#include <string>
#include <vector>

using namespace gv;

// ====================================================================
// class factory
// ====================================================================

namespace {

class Factory final : public IClassFactory {
public:
    explicit Factory(Kind kind) : kind_(kind) { ++g_objects; }
    ~Factory() { --g_objects; }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override
    {
        if (!ppv)
            return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IClassFactory) {
            *ppv = static_cast<IClassFactory *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++ref_; }
    STDMETHODIMP_(ULONG) Release() override
    {
        long r = --ref_;
        if (!r)
            delete this;
        return r;
    }
    STDMETHODIMP CreateInstance(IUnknown *outer, REFIID riid, void **ppv) override
    {
        if (!ppv)
            return E_POINTER;
        *ppv = nullptr;
        if (outer)
            return CLASS_E_NOAGGREGATION;
        return createFilter(kind_, riid, ppv);
    }
    STDMETHODIMP LockServer(BOOL lock) override
    {
        if (lock)
            ++g_locks;
        else
            --g_locks;
        return S_OK;
    }

private:
    std::atomic<long> ref_{1};
    Kind kind_;
};

}  // namespace

extern "C" BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = inst;
        DisableThreadLibraryCalls(inst);
    }
    return TRUE;
}

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, void **ppv)
{
    if (!ppv)
        return E_POINTER;
    *ppv = nullptr;
    Kind kind;
    if (rclsid == CLSID_GVUSB2Video)
        kind = Kind::Video;
    else if (rclsid == CLSID_GVUSB2Audio)
        kind = Kind::Audio;
    else
        return CLASS_E_CLASSNOTAVAILABLE;
    auto *f = new (std::nothrow) Factory(kind);
    if (!f)
        return E_OUTOFMEMORY;
    HRESULT hr = f->QueryInterface(riid, ppv);
    f->Release();
    return hr;
}

STDAPI DllCanUnloadNow()
{
    return (g_objects == 0 && g_locks == 0) ? S_OK : S_FALSE;
}

// ====================================================================
// registration
// ====================================================================

// IAMFilterData (fil_data.h; not in the mingw-w64 headers). quartz's
// FilterMapper2 builds the FilterData blob the device enumerator expects.
// It MUST have external linkage: inside an anonymous namespace GCC knows
// every implementation of the type is in this file, finds none, and
// devirtualises the call to __cxa_pure_virtual (a weak, unresolved symbol
// here), so regsvr32 crashed (2026-12-08).
struct IAMFilterDataGvusb2 : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE ParseFilterData(BYTE *rgbFilterData, ULONG cb,
                                                      BYTE **prgbRegFilter2) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateFilterData(REGFILTER2 *prf2,
                                                       BYTE **prgbFilterData, ULONG *pcb) = 0;
};

namespace {

const IID IID_IAMFilterDataLocal = {
    0x97f7c4d4, 0x547b, 0x4a5f, {0x83, 0x32, 0x53, 0x64, 0x30, 0xad, 0x2e, 0x4d}};

std::wstring guidString(REFGUID g)
{
    wchar_t b[64];
    StringFromGUID2(g, b, 64);
    return b;
}

LONG setString(HKEY root, const std::wstring &key, const wchar_t *name, const std::wstring &val)
{
    HKEY k;
    LONG r = RegCreateKeyExW(root, key.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k,
                             nullptr);
    if (r != ERROR_SUCCESS)
        return r;
    r = RegSetValueExW(k, name, 0, REG_SZ, reinterpret_cast<const BYTE *>(val.c_str()),
                       (DWORD)((val.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(k);
    return r;
}


LONG setBinary(HKEY root, const std::wstring &key, const wchar_t *name, const BYTE *p,
               DWORD n)
{
    HKEY k;
    LONG r = RegCreateKeyExW(root, key.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k,
                             nullptr);
    if (r != ERROR_SUCCESS)
        return r;
    r = RegSetValueExW(k, name, 0, REG_BINARY, p, n);
    RegCloseKey(k);
    return r;
}

bool isElevated()
{
    HANDLE tok = nullptr;
    TOKEN_ELEVATION e{};
    DWORD n = 0;
    bool r = false;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) {
        if (GetTokenInformation(tok, TokenElevation, &e, sizeof(e), &n))
            r = e.TokenIsElevated != 0;
        CloseHandle(tok);
    }
    return r;
}

// FilterData for one capture output pin of 'major'/'sub' (empty on failure)
std::vector<BYTE> filterData(const GUID &major, const GUID &sub)
{
    std::vector<BYTE> out;
    IAMFilterDataGvusb2 *fd = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FilterMapper2, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IAMFilterDataLocal, reinterpret_cast<void **>(&fd))))
        return out;
    REGPINTYPES type = {&major, &sub};
    REGFILTERPINS2 pin{};
    pin.dwFlags = REG_PINFLAG_B_OUTPUT;
    pin.cInstances = 1;
    pin.nMediaTypes = 1;
    pin.lpMediaType = &type;
    pin.clsPinCategory = &PIN_CATEGORY_CAPTURE;
    REGFILTER2 rf2{};
    rf2.dwVersion = 2;
    rf2.dwMerit = MERIT_DO_NOT_USE;
    rf2.cPins2 = 1;
    rf2.rgPins2 = &pin;
    BYTE *data = nullptr;
    ULONG n = 0;
    if (SUCCEEDED(fd->CreateFilterData(&rf2, &data, &n)) && data) {
        out.assign(data, data + n);
        CoTaskMemFree(data);
    }
    fd->Release();
    return out;
}

struct Instance {
    const wchar_t *key;
    const wchar_t *name;
    const CLSID *clsid;
    const GUID *category;
    bool video;
};

const Instance kInstances[] = {
    {GVUSB2_INST_VIDEO, GVUSB2_NAME_VIDEO, &CLSID_GVUSB2Video,
     &CLSID_VideoInputDeviceCategory, true},
    {GVUSB2_INST_AUDIO, GVUSB2_NAME_AUDIO, &CLSID_GVUSB2Audio,
     &CLSID_AudioInputDeviceCategory, false},
};

// the instance an older version registered for the S-Video input
std::wstring oldSvideoKey()
{
    return L"Software\\Classes\\CLSID\\" + guidString(CLSID_VideoInputDeviceCategory) +
           L"\\Instance\\" GVUSB2_INST_OLD_SVIDEO;
}

HRESULT registerIn(HKEY root)
{
    wchar_t path[MAX_PATH];
    if (!GetModuleFileNameW(g_module, path, MAX_PATH))
        return HRESULT_FROM_WIN32(GetLastError());

    const std::wstring classes = L"Software\\Classes\\CLSID\\";
    struct {
        const CLSID *clsid;
        const wchar_t *desc;
    } servers[] = {{&CLSID_GVUSB2Video, L"GV-USB2 Video Capture"},
                   {&CLSID_GVUSB2Audio, L"GV-USB2 Audio Capture"}};
    for (auto &s : servers) {
        const std::wstring key = classes + guidString(*s.clsid);
        LONG r = setString(root, key, nullptr, s.desc);
        if (!r)
            r = setString(root, key + L"\\InprocServer32", nullptr, path);
        if (!r)
            r = setString(root, key + L"\\InprocServer32", L"ThreadingModel", L"Both");
        if (r)
            return HRESULT_FROM_WIN32(r);
    }

    RegDeleteTreeW(root, oldSvideoKey().c_str());
    const std::vector<BYTE> vdata = filterData(MEDIATYPE_Video, MEDIASUBTYPE_UYVY);
    const std::vector<BYTE> adata = filterData(MEDIATYPE_Audio, MEDIASUBTYPE_PCM);
    for (auto &in : kInstances) {
        const std::wstring key =
            classes + guidString(*in.category) + L"\\Instance\\" + in.key;
        LONG r = setString(root, key, L"FriendlyName", in.name);
        if (!r)
            r = setString(root, key, L"CLSID", guidString(*in.clsid));
        if (!r && in.video)   // the former Composite device's input value
            RegDeleteKeyValueW(root, key.c_str(), L"GVUSB2Input");
        const auto &fd = in.video ? vdata : adata;
        if (!r && !fd.empty())
            r = setBinary(root, key, L"FilterData", fd.data(), (DWORD)fd.size());
        if (r)
            return HRESULT_FROM_WIN32(r);
    }
    log("registered in %s (%ls); FilterData %s", root == HKEY_LOCAL_MACHINE ? "HKLM" : "HKCU",
        path, vdata.empty() ? "not available" : "written");
    return S_OK;
}

void unregisterIn(HKEY root)
{
    const std::wstring classes = L"Software\\Classes\\CLSID\\";
    for (auto &in : kInstances)
        RegDeleteTreeW(root, (classes + guidString(*in.category) + L"\\Instance\\" + in.key)
                                 .c_str());
    RegDeleteTreeW(root, oldSvideoKey().c_str());
    RegDeleteTreeW(root, (classes + guidString(CLSID_GVUSB2Video)).c_str());
    RegDeleteTreeW(root, (classes + guidString(CLSID_GVUSB2Audio)).c_str());
}

struct ComInit {
    HRESULT hr;
    ComInit() : hr(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)) {}
    ~ComInit()
    {
        if (SUCCEEDED(hr))
            CoUninitialize();
    }
};

}  // namespace

STDAPI DllRegisterServer()
{
    ComInit com;
    return registerIn(isElevated() ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER);
}

STDAPI DllUnregisterServer()
{
    unregisterIn(HKEY_CURRENT_USER);
    if (isElevated())
        unregisterIn(HKEY_LOCAL_MACHINE);
    log("unregistered");
    return S_OK;
}

// regsvr32 /n /i:user | /i:machine (with /u to unregister that scope)
STDAPI DllInstall(BOOL install, LPCWSTR cmd)
{
    ComInit com;
    HKEY root = HKEY_CURRENT_USER;
    if (cmd && !_wcsicmp(cmd, L"machine")) {
        if (!isElevated())
            return E_ACCESSDENIED;
        root = HKEY_LOCAL_MACHINE;
    } else if (cmd && *cmd && _wcsicmp(cmd, L"user")) {
        return E_INVALIDARG;
    }
    if (install)
        return registerIn(root);
    unregisterIn(root);
    return S_OK;
}
