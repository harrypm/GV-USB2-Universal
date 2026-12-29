// SPDX-License-Identifier: GPL-3.0-or-later
//
// gvusb2-dshow: capture source filter + output pin (see filter.h).
#include "filter.h"

#include <cstring>
#include <cwchar>

#ifndef KSPROPERTY_SUPPORT_GET
#define KSPROPERTY_SUPPORT_GET 1
#endif

namespace gv {

static const long kVideoBuffers = 4;
static const long kAudioBuffers = 16;
// 10 ms of audio per sample
static const size_t kAudioChunk = GVUSB2_AUDIO_RATE / 100 * GVUSB2_AUDIO_FRAME;
static const wchar_t kPinName[] = L"Capture";

// ====================================================================
// enumerators
// ====================================================================

class PinEnum final : public IEnumPins {
public:
    PinEnum(CaptureFilter *f, IPin *pin, ULONG pos) : f_(f), pin_(pin), pos_(pos)
    {
        f_->AddRef();
        ++g_objects;
    }
    ~PinEnum()
    {
        f_->Release();
        --g_objects;
    }
    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override
    {
        if (!ppv)
            return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IEnumPins) {
            *ppv = static_cast<IEnumPins *>(this);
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
    STDMETHODIMP Next(ULONG c, IPin **pp, ULONG *fetched) override
    {
        if (!pp)
            return E_POINTER;
        if (c > 1 && !fetched)
            return E_INVALIDARG;
        ULONG n = 0;
        while (n < c && pos_ < 1) {
            pp[n] = pin_;
            pin_->AddRef();
            n++;
            pos_++;
        }
        if (fetched)
            *fetched = n;
        return n == c ? S_OK : S_FALSE;
    }
    STDMETHODIMP Skip(ULONG c) override
    {
        pos_ += c;
        if (pos_ > 1) {
            pos_ = 1;
            return S_FALSE;
        }
        return S_OK;
    }
    STDMETHODIMP Reset() override
    {
        pos_ = 0;
        return S_OK;
    }
    STDMETHODIMP Clone(IEnumPins **pp) override
    {
        if (!pp)
            return E_POINTER;
        *pp = new (std::nothrow) PinEnum(f_, pin_, pos_);
        return *pp ? S_OK : E_OUTOFMEMORY;
    }

private:
    std::atomic<long> ref_{1};
    CaptureFilter *f_;
    IPin *pin_;
    ULONG pos_;
};

class TypeEnum final : public IEnumMediaTypes {
public:
    // takes ownership of the types
    explicit TypeEnum(std::vector<AM_MEDIA_TYPE> types, ULONG pos = 0)
        : types_(std::move(types)), pos_(pos)
    {
        ++g_objects;
    }
    ~TypeEnum()
    {
        for (auto &t : types_)
            freeMediaType(t);
        --g_objects;
    }
    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override
    {
        if (!ppv)
            return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IEnumMediaTypes) {
            *ppv = static_cast<IEnumMediaTypes *>(this);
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
    STDMETHODIMP Next(ULONG c, AM_MEDIA_TYPE **pp, ULONG *fetched) override
    {
        if (!pp)
            return E_POINTER;
        if (c > 1 && !fetched)
            return E_INVALIDARG;
        ULONG n = 0;
        while (n < c && pos_ < types_.size()) {
            pp[n] = createMediaType(&types_[pos_]);
            if (!pp[n])
                break;
            n++;
            pos_++;
        }
        if (fetched)
            *fetched = n;
        return n == c ? S_OK : S_FALSE;
    }
    STDMETHODIMP Skip(ULONG c) override
    {
        pos_ += c;
        if (pos_ > types_.size()) {
            pos_ = (ULONG)types_.size();
            return S_FALSE;
        }
        return S_OK;
    }
    STDMETHODIMP Reset() override
    {
        pos_ = 0;
        return S_OK;
    }
    STDMETHODIMP Clone(IEnumMediaTypes **pp) override
    {
        if (!pp)
            return E_POINTER;
        std::vector<AM_MEDIA_TYPE> copy(types_.size());
        for (size_t i = 0; i < types_.size(); i++)
            copyMediaType(&copy[i], &types_[i]);
        *pp = new (std::nothrow) TypeEnum(std::move(copy), pos_);
        return *pp ? S_OK : E_OUTOFMEMORY;
    }

private:
    std::atomic<long> ref_{1};
    std::vector<AM_MEDIA_TYPE> types_;
    ULONG pos_;
};

// ====================================================================
// pin
// ====================================================================

CapturePin::CapturePin(CaptureFilter *filter) : filter_(filter) {}

CapturePin::~CapturePin()
{
    monitorStop_ = true;
    if (monitor_.joinable())
        monitor_.join();
    if (alloc_)
        alloc_->Release();
    if (input_)
        input_->Release();
    if (peer_)
        peer_->Release();
    if (clock_)
        clock_->Release();
    freeMediaType(mt_);
}

STDMETHODIMP CapturePin::QueryInterface(REFIID riid, void **ppv)
{
    if (!ppv)
        return E_POINTER;
    if (riid == IID_IUnknown || riid == IID_IPin)
        *ppv = static_cast<IPin *>(this);
    else if (riid == IID_IAMStreamConfig)
        *ppv = static_cast<IAMStreamConfig *>(this);
    else if (riid == IID_IKsPropertySet)
        *ppv = static_cast<IKsPropertySet *>(this);
    else {
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG) CapturePin::AddRef() { return filter_->AddRef(); }
STDMETHODIMP_(ULONG) CapturePin::Release() { return filter_->Release(); }

long CapturePin::sampleBytes() const
{
    if (filter_->kind() == Kind::Audio)
        return (long)kAudioChunk;
    return 720L * videoHeight(mode_.std, mode_.vbi) * 2L;
}

std::vector<AM_MEDIA_TYPE> CapturePin::offeredTypes()
{
    std::vector<AM_MEDIA_TYPE> v;
    AM_MEDIA_TYPE mt;

    if (filter_->kind() == Kind::Audio) {
        if (SUCCEEDED(fillAudioType(&mt)))
            v.push_back(mt);
        return v;
    }
    if (formatSet_) {
        if (SUCCEEDED(fillVideoType(setMode_, &mt)))
            v.push_back(mt);
        return v;
    }
    // no format chosen: the last detected standard first, the VBI frames
    // after every plain type (a receiver taking the first type it likes
    // gets the picture). Never touches the device: ffmpeg -list_devices
    // enumerates every device's types.
    const gvusb2_standard def =
        readSetting(L"LastStandard", GVUSB2_PAL) == GVUSB2_NTSC ? GVUSB2_NTSC : GVUSB2_PAL;
    for (int pass = 0; pass < 4; pass++) {
        const bool vbi = pass >= 2, wantDef = (pass % 2) == 0;
        for (int i = 0; i < videoModeCount(); i++) {
            const VideoMode m = videoModeAt(i);
            if (m.vbi != vbi || (m.std == def) != wantDef)
                continue;
            if (SUCCEEDED(fillVideoType(m, &mt)))
                v.push_back(mt);
        }
    }
    return v;
}

HRESULT CapturePin::currentType(AM_MEDIA_TYPE *mt)
{
    if (peer_)
        return copyMediaType(mt, &mt_);
    if (filter_->kind() == Kind::Audio)
        return fillAudioType(mt);
    if (formatSet_)
        return fillVideoType(setMode_, mt);
    // the application set nothing: what is on the input now
    const VideoMode m{filter_->defaultStandard(), false, true};
    return fillVideoType(m, mt);
}

// ---------------------------------------------------------------- IPin

STDMETHODIMP CapturePin::Connect(IPin *recv, const AM_MEDIA_TYPE *pmt)
{
    if (!recv)
        return E_POINTER;
    std::lock_guard<std::recursive_mutex> lk(filter_->lock());
    if (peer_)
        return VFW_E_ALREADY_CONNECTED;
    if (filter_->state() != State_Stopped)
        return VFW_E_NOT_STOPPED;

    std::vector<AM_MEDIA_TYPE> cands = offeredTypes();
    HRESULT hr = VFW_E_NO_ACCEPTABLE_TYPES;
    for (auto &c : cands) {
        if (!partialMatch(&c, pmt))
            continue;
        hr = tryConnect(recv, &c);
        if (SUCCEEDED(hr))
            break;
    }
    for (auto &c : cands)
        freeMediaType(c);
    if (FAILED(hr))
        log("%s pin: connect failed (0x%08lx)",
            filter_->kind() == Kind::Video ? "video" : "audio", (unsigned long)hr);
    return hr;
}

HRESULT CapturePin::tryConnect(IPin *recv, const AM_MEDIA_TYPE *mt)
{
    HRESULT hr = recv->ReceiveConnection(this, mt);
    if (FAILED(hr))
        return hr;

    IMemInputPin *mip = nullptr;
    hr = recv->QueryInterface(IID_IMemInputPin, reinterpret_cast<void **>(&mip));
    if (FAILED(hr)) {
        recv->Disconnect();
        return VFW_E_NO_TRANSPORT;
    }
    if (filter_->kind() == Kind::Video)
        matchVideoType(mt, &mode_);
    hr = decideAllocator(mip, mt);
    if (FAILED(hr)) {
        mip->Release();
        recv->Disconnect();
        return hr;
    }
    peer_ = recv;
    peer_->AddRef();
    input_ = mip;
    copyMediaType(&mt_, mt);
    if (filter_->kind() == Kind::Video)
        log("video pin connected: %s 720x%d %s %s%s", stdName(mode_.std),
            videoHeight(mode_.std, mode_.vbi), mode_.yuy2 ? "YUY2" : "UYVY",
            mode_.vih2 ? "VIH2" : "VIH", mode_.vbi ? " (VBI frame: 32 VBI rows on top)" : "");
    else
        log("audio pin connected: PCM 48000 Hz 16-bit stereo");
    return S_OK;
}

HRESULT CapturePin::decideAllocator(IMemInputPin *mip, const AM_MEDIA_TYPE *mt)
{
    (void)mt;
    ALLOCATOR_PROPERTIES req{}, want{}, got{};
    mip->GetAllocatorRequirements(&req);   // optional for the receiver

    want.cBuffers = filter_->kind() == Kind::Video ? kVideoBuffers : kAudioBuffers;
    if (req.cBuffers > want.cBuffers)
        want.cBuffers = req.cBuffers;
    // video: room for the larger standard (PAL) in the connected frame
    // mode (plain or VBI), so a running capture can switch between PAL and
    // NTSC without new buffers (switchStandardLive). tryConnect set mode_.
    want.cbBuffer = filter_->kind() == Kind::Video
                        ? 720L * videoHeight(GVUSB2_PAL, mode_.vbi) * 2L
                        : sampleBytes();
    if (req.cbBuffer > want.cbBuffer)
        want.cbBuffer = req.cbBuffer;
    want.cbAlign = req.cbAlign > 1 ? req.cbAlign : 1;
    want.cbPrefix = req.cbPrefix;

    IMemAllocator *a = nullptr;
    HRESULT hr = mip->GetAllocator(&a);
    if (SUCCEEDED(hr) && a) {
        hr = a->SetProperties(&want, &got);
        if (SUCCEEDED(hr) && got.cbBuffer >= sampleBytes() && got.cBuffers >= 1 &&
            SUCCEEDED(mip->NotifyAllocator(a, FALSE))) {
            alloc_ = a;
            return S_OK;
        }
        a->Release();
        a = nullptr;
    }
    // the receiver has none (ffmpeg): our own
    hr = CoCreateInstance(CLSID_MemoryAllocator, nullptr, CLSCTX_INPROC_SERVER,
                          IID_IMemAllocator, reinterpret_cast<void **>(&a));
    if (FAILED(hr))
        return hr;
    hr = a->SetProperties(&want, &got);
    if (FAILED(hr) || got.cbBuffer < sampleBytes() || got.cBuffers < 1) {
        a->Release();
        return FAILED(hr) ? hr : E_FAIL;
    }
    hr = mip->NotifyAllocator(a, FALSE);
    if (FAILED(hr)) {
        a->Release();
        return hr;
    }
    alloc_ = a;
    return S_OK;
}

STDMETHODIMP CapturePin::ReceiveConnection(IPin *, const AM_MEDIA_TYPE *)
{
    return E_UNEXPECTED;   // output pin
}

STDMETHODIMP CapturePin::Disconnect()
{
    std::lock_guard<std::recursive_mutex> lk(filter_->lock());
    if (!peer_)
        return S_FALSE;
    if (filter_->state() != State_Stopped)
        return VFW_E_NOT_STOPPED;
    if (alloc_) {
        alloc_->Decommit();
        alloc_->Release();
        alloc_ = nullptr;
    }
    input_->Release();
    input_ = nullptr;
    peer_->Release();
    peer_ = nullptr;
    freeMediaType(mt_);
    ZeroMemory(&mt_, sizeof(mt_));
    return S_OK;
}

STDMETHODIMP CapturePin::ConnectedTo(IPin **pPin)
{
    if (!pPin)
        return E_POINTER;
    std::lock_guard<std::recursive_mutex> lk(filter_->lock());
    *pPin = peer_;
    if (!peer_)
        return VFW_E_NOT_CONNECTED;
    peer_->AddRef();
    return S_OK;
}

STDMETHODIMP CapturePin::ConnectionMediaType(AM_MEDIA_TYPE *pmt)
{
    if (!pmt)
        return E_POINTER;
    std::lock_guard<std::recursive_mutex> lk(filter_->lock());
    if (!peer_) {
        ZeroMemory(pmt, sizeof(*pmt));
        return VFW_E_NOT_CONNECTED;
    }
    return copyMediaType(pmt, &mt_);
}

STDMETHODIMP CapturePin::QueryPinInfo(PIN_INFO *pInfo)
{
    if (!pInfo)
        return E_POINTER;
    pInfo->pFilter = static_cast<IBaseFilter *>(filter_);
    filter_->AddRef();
    pInfo->dir = PINDIR_OUTPUT;
    wcsncpy(pInfo->achName, kPinName, MAX_PIN_NAME - 1);
    pInfo->achName[MAX_PIN_NAME - 1] = 0;
    return S_OK;
}

STDMETHODIMP CapturePin::QueryDirection(PIN_DIRECTION *pPinDir)
{
    if (!pPinDir)
        return E_POINTER;
    *pPinDir = PINDIR_OUTPUT;
    return S_OK;
}

STDMETHODIMP CapturePin::QueryId(LPWSTR *Id)
{
    if (!Id)
        return E_POINTER;
    *Id = static_cast<LPWSTR>(CoTaskMemAlloc(sizeof(kPinName)));
    if (!*Id)
        return E_OUTOFMEMORY;
    memcpy(*Id, kPinName, sizeof(kPinName));
    return S_OK;
}

STDMETHODIMP CapturePin::QueryAccept(const AM_MEDIA_TYPE *pmt)
{
    if (!pmt)
        return E_POINTER;
    if (filter_->kind() == Kind::Audio)
        return matchAudioType(pmt) ? S_OK : S_FALSE;
    VideoMode m;
    if (!matchVideoType(pmt, &m))
        return S_FALSE;
    if (formatSet_ && (m.std != setMode_.std || m.yuy2 != setMode_.yuy2 ||
                       m.vbi != setMode_.vbi))
        return S_FALSE;
    // the frame mode (picture or VBI frame) never changes while connected
    if (peer_ && m.vbi != mode_.vbi)
        return S_FALSE;
    return S_OK;
}

STDMETHODIMP CapturePin::EnumMediaTypes(IEnumMediaTypes **ppEnum)
{
    if (!ppEnum)
        return E_POINTER;
    std::lock_guard<std::recursive_mutex> lk(filter_->lock());
    *ppEnum = new (std::nothrow) TypeEnum(offeredTypes());
    return *ppEnum ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP CapturePin::QueryInternalConnections(IPin **, ULONG *) { return E_NOTIMPL; }
STDMETHODIMP CapturePin::EndOfStream() { return E_UNEXPECTED; }
STDMETHODIMP CapturePin::BeginFlush() { return E_UNEXPECTED; }
STDMETHODIMP CapturePin::EndFlush() { return E_UNEXPECTED; }
STDMETHODIMP CapturePin::NewSegment(REFERENCE_TIME, REFERENCE_TIME, double) { return S_OK; }

// ---------------------------------------------------- IAMStreamConfig

STDMETHODIMP CapturePin::SetFormat(AM_MEDIA_TYPE *pmt)
{
    std::lock_guard<std::recursive_mutex> lk(filter_->lock());
    if (filter_->state() != State_Stopped)
        return VFW_E_NOT_STOPPED;
    if (!pmt) {   // back to the default
        formatSet_ = false;
        return S_OK;
    }
    if (filter_->kind() == Kind::Audio)
        return matchAudioType(pmt) ? S_OK : VFW_E_INVALIDMEDIATYPE;

    VideoMode m;
    if (!matchVideoType(pmt, &m)) {
        log("SetFormat: not a GV-USB2 mode (720x576 @ 25 / 720x480 @ 29.97, or with the "
            "VBI rows 720x608 / 720x512; UYVY / YUY2)");
        return VFW_E_INVALIDMEDIATYPE;
    }
    if (peer_ && (m.std != mode_.std || m.yuy2 != mode_.yuy2 || m.vbi != mode_.vbi))
        return VFW_E_ALREADY_CONNECTED;
    formatSet_ = true;
    setMode_ = m;
    log("SetFormat: %s 720x%d %s%s", stdName(m.std), videoHeight(m.std, m.vbi),
        m.yuy2 ? "YUY2" : "UYVY", m.vbi ? " (VBI frame)" : "");
    return S_OK;
}

STDMETHODIMP CapturePin::GetFormat(AM_MEDIA_TYPE **ppmt)
{
    if (!ppmt)
        return E_POINTER;
    std::lock_guard<std::recursive_mutex> lk(filter_->lock());
    AM_MEDIA_TYPE mt;
    HRESULT hr = currentType(&mt);
    if (FAILED(hr))
        return hr;
    *ppmt = static_cast<AM_MEDIA_TYPE *>(CoTaskMemAlloc(sizeof(AM_MEDIA_TYPE)));
    if (!*ppmt) {
        freeMediaType(mt);
        return E_OUTOFMEMORY;
    }
    **ppmt = mt;   // takes over pbFormat
    return S_OK;
}

STDMETHODIMP CapturePin::GetNumberOfCapabilities(int *piCount, int *piSize)
{
    if (!piCount || !piSize)
        return E_POINTER;
    if (filter_->kind() == Kind::Audio) {
        *piCount = 1;
        *piSize = sizeof(AUDIO_STREAM_CONFIG_CAPS);
    } else {
        *piCount = videoModeCount();
        *piSize = sizeof(VIDEO_STREAM_CONFIG_CAPS);
    }
    return S_OK;
}

STDMETHODIMP CapturePin::GetStreamCaps(int i, AM_MEDIA_TYPE **ppmt, BYTE *pSCC)
{
    if (!ppmt || !pSCC)
        return E_POINTER;
    AM_MEDIA_TYPE mt;
    HRESULT hr;

    if (filter_->kind() == Kind::Audio) {
        if (i != 0)
            return S_FALSE;
        hr = fillAudioType(&mt);
        if (FAILED(hr))
            return hr;
        fillAudioCaps(reinterpret_cast<AUDIO_STREAM_CONFIG_CAPS *>(pSCC));
    } else {
        if (i < 0 || i >= videoModeCount())
            return S_FALSE;
        /*
         * The standard on the input first. ffmpeg given a pixel format but
         * no size (Vrecord: format uyvy422, size Auto) skips GetFormat
         * and takes the first matching cap: with a fixed order that was
         * always PAL, so an NTSC source opened as PAL and the capture
         * ended at once (seen 2026-12-08). Detection is cached per filter.
         */
        std::lock_guard<std::recursive_mutex> lk(filter_->lock());
        const gvusb2_standard first =
            formatSet_ ? setMode_.std : filter_->defaultStandard();
        const VideoMode m = videoModeAt(i, first);
        hr = fillVideoType(m, &mt);
        if (FAILED(hr))
            return hr;
        fillVideoCaps(m, reinterpret_cast<VIDEO_STREAM_CONFIG_CAPS *>(pSCC));
    }
    *ppmt = static_cast<AM_MEDIA_TYPE *>(CoTaskMemAlloc(sizeof(AM_MEDIA_TYPE)));
    if (!*ppmt) {
        freeMediaType(mt);
        return E_OUTOFMEMORY;
    }
    **ppmt = mt;
    return S_OK;
}

// ------------------------------------------------------ IKsPropertySet

STDMETHODIMP CapturePin::Set(REFGUID, DWORD, LPVOID, DWORD, LPVOID, DWORD)
{
    return E_NOTIMPL;
}

STDMETHODIMP CapturePin::Get(REFGUID guidPropSet, DWORD dwPropID, LPVOID, DWORD,
                             LPVOID pPropData, DWORD cbPropData, DWORD *pcbReturned)
{
    if (guidPropSet != AMPROPSETID_Pin)
        return E_PROP_SET_UNSUPPORTED;
    if (dwPropID != AMPROPERTY_PIN_CATEGORY)
        return E_PROP_ID_UNSUPPORTED;
    if (!pPropData && !pcbReturned)
        return E_POINTER;
    if (pcbReturned)
        *pcbReturned = sizeof(GUID);
    if (!pPropData)
        return S_OK;
    if (cbPropData < sizeof(GUID))
        return E_UNEXPECTED;
    *static_cast<GUID *>(pPropData) = PIN_CATEGORY_CAPTURE;
    return S_OK;
}

STDMETHODIMP CapturePin::QuerySupported(REFGUID guidPropSet, DWORD dwPropID,
                                        DWORD *pTypeSupport)
{
    if (guidPropSet != AMPROPSETID_Pin)
        return E_PROP_SET_UNSUPPORTED;
    if (dwPropID != AMPROPERTY_PIN_CATEGORY)
        return E_PROP_ID_UNSUPPORTED;
    if (pTypeSupport)
        *pTypeSupport = KSPROPERTY_SUPPORT_GET;
    return S_OK;
}

// ------------------------------------------------------------ streaming

HRESULT CapturePin::active(std::string *err)
{
    if (!peer_ || !alloc_)
        return S_OK;   // nothing to feed
    HRESULT hr = alloc_->Commit();
    if (FAILED(hr)) {
        *err = "allocator commit failed";
        return hr;
    }
    auto s = filter_->session(err);
    if (!s) {
        alloc_->Decommit();
        return E_FAIL;
    }
    int r;
    if (filter_->kind() == Kind::Video)
        r = s->startVideo(mode_.std, mode_.vbi, filter_->input(), &CapturePin::videoThunk, this,
                          err);
    else
        r = s->startAudio(kAudioChunk, &CapturePin::audioThunk, this, err);
    if (r) {
        alloc_->Decommit();
        return E_FAIL;
    }
    streaming_ = true;
    delivered_ = gaps_ = refused_ = noBuffer_ = early_ = 0;
    monitorStop_ = false;
    monitor_ = std::thread(&CapturePin::monitorLoop, this, s);
    return S_OK;
}

void CapturePin::endStream(HRESULT why)
{
    // ffmpeg's dshow input (and most applications) end the capture on
    // EC_ERRORABORT; EC_DEVICE_LOST would carry an IUnknown whose release
    // rules vary between hosts, so one code for both causes
    IMediaEventSink *sink = filter_->eventSink();
    if (sink) {
        sink->Notify(EC_ERRORABORT, (LONG_PTR)why, 0);
        sink->Release();
    }
}

bool CapturePin::capturingStandard(gvusb2_standard *out) const
{
    if (!streaming_ || filter_->kind() != Kind::Video)
        return false;
    *out = mode_.std;
    return true;
}

void CapturePin::monitorLoop(std::shared_ptr<Session> s)
{
    const bool video = filter_->kind() == Kind::Video;
    int mismatches = 0;
    // audio, lock on: its state in the log when it changes and every 5 min
    int lockSeen = -1, lockPolls = 0;
    // the controls as applied: changes another process saves are written
    // to the decoder within one poll
    ControlValues applied = loadControls();
    if (video)
        s->applyControls(applied, nullptr);

    // every 200 ms (was 500, 2026-12-09): a PAL/NTSC change ends the stream
    // 0.4-0.6 s after the decoder locks to it (was 0.5-1.0 s); controls and
    // the input another process saves apply within 0.2 s
    while (!monitorStop_) {
        for (int i = 0; i < 4 && !monitorStop_; i++)
            Sleep(50);
        if (monitorStop_)
            break;

        const int h = s->health();
        if (h == GVUSB2_ERR_DISCONNECTED || h == GVUSB2_ERR_USB) {
            log("%s: %s - ending the stream", video ? "video" : "audio",
                h == GVUSB2_ERR_DISCONNECTED ? "GV-USB2 disconnected"
                                             : "all USB transfers failed");
            endStream(HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_CONNECTED));
            break;
        }
        if (!video) {
            gvusb2_audio_lock_stats lk;
            s->audioLock(&lk);
            if (lk.mode != GVUSB2_AUDIO_LOCK_OFF &&
                (lk.state != lockSeen || ++lockPolls >= 1500)) {
                log("audio lock: %s, ratio %+.1f ppm, error %+.3f ms, in=%llu out=%llu frames, "
                    "slips=%llu, resyncs=%llu",
                    lockState(lk.state), lk.ratio_ppm, lk.error_ms,
                    (unsigned long long)lk.in_frames, (unsigned long long)lk.out_frames,
                    (unsigned long long)lk.slips, (unsigned long long)lk.resyncs);
                lockSeen = lk.state;
                lockPolls = 0;
            }
            continue;
        }

        const ControlValues now_controls = loadControls();
        if (!(now_controls == applied)) {
            s->applyControls(now_controls, &applied);
            applied = now_controls;
        }
        // the input chosen in another process (IAMCrossbar::Route): the
        // decoder switches and relocks, the stream goes on
        const gvusb2_input wanted = loadInput();
        if (wanted != s->input()) {
            s->setInput(wanted);
            mismatches = 0;
            continue;   // the status register still shows the old input
        }

        // the source's standard, debounced: a locked signal of the other
        // line rate in three polls in a row (0.4-0.6 s; a dropout while a
        // tape winds unlocks the decoder and starts the count again)
        gvusb2_signal sig;
        const bool read = s->signal(&sig) == GVUSB2_OK;
        if (read) {
            // for applications reading the signal from their own process
            // (IAMAnalogVideoDecoder): what this capture sees
            lastStatus_.tick = GetTickCount64();
            lastStatus_.pid = GetCurrentProcessId();
            lastStatus_.streaming = 1;
            lastStatus_.standard = (DWORD)mode_.std;
            lastStatus_.present = sig.present ? 1 : 0;
            lastStatus_.locked = sig.locked ? 1 : 0;
            lastStatus_.is50hz = sig.is_50hz ? 1 : 0;
            lastStatus_.raw = sig.raw;
            haveStatus_ = true;
            publishStatus(lastStatus_);
        }
        if (!read || !sig.locked || sig.is_50hz == (mode_.std == GVUSB2_PAL)) {
            mismatches = 0;
            continue;
        }
        if (++mismatches < 3)
            continue;
        const gvusb2_standard now = sig.is_50hz ? GVUSB2_PAL : GVUSB2_NTSC;
        writeSetting(L"LastStandard", (DWORD)now);
        const gvusb2_standard was = mode_.std;
        const LiveSwitch sw = switchStandardLive(s, now);
        if (sw == LiveSwitch::Done) {
            mismatches = 0;
            continue;
        }
        if (sw == LiveSwitch::NotAccepted)
            log("video: the source changed to %s while capturing %s - ending the stream "
                "(the receiver keeps its frame size; restart it, with the size on Auto it "
                "opens as %s)",
                stdName(now), stdName(was), stdName(now));
        endStream(VFW_E_TYPE_NOT_ACCEPTED);
        break;
    }
}

CapturePin::LiveSwitch CapturePin::switchStandardLive(const std::shared_ptr<Session> &s,
                                                      gvusb2_standard to)
{
    const ULONGLONG t0 = GetTickCount64();
    const gvusb2_standard from = mode_.std;
    VideoMode next = mode_;
    next.std = to;
    AM_MEDIA_TYPE mt{};
    if (FAILED(fillVideoType(next, &mt)))
        return LiveSwitch::NotAccepted;
    // our allocator holds a PAL frame of the connected frame mode
    // (decideAllocator); a receiver's own allocator may hold less. The
    // frame mode stays: a VBI capture switches to the other VBI frame.
    ALLOCATOR_PROPERTIES props{};
    if (!alloc_ || FAILED(alloc_->GetProperties(&props)) ||
        props.cbBuffer < 720L * videoHeight(to, next.vbi) * 2L || !peer_ ||
        peer_->QueryAccept(&mt) != S_OK) {
        freeMediaType(mt);
        return LiveSwitch::NotAccepted;
    }

    // the device stream stops (the delivery thread is joined), switches
    // and starts again; the graph keeps running, the samples meanwhile
    // are just not there (about a second: the decoder settles)
    s->stopVideo();
    {
        std::lock_guard<std::recursive_mutex> lk(filter_->lock());
        mode_ = next;
        if (formatSet_)
            setMode_.std = to;
        freeMediaType(mt_);
        copyMediaType(&mt_, &mt);
    }
    {
        std::lock_guard<std::mutex> lk(typeLock_);
        if (typePending_)
            freeMediaType(pendingType_);
        pendingType_ = mt;   // takes over pbFormat
        typePending_ = true;
    }
    first_ = true;   // the new stream's times start from the clock again
    std::string err;
    if (s->startVideo(to, next.vbi, filter_->input(), &CapturePin::videoThunk, this, &err)) {
        log("video: the source changed to %s while capturing %s - switching the running "
            "capture failed (%s); ending the stream",
            stdName(to), stdName(from), err.c_str());
        return LiveSwitch::Failed;
    }
    log("video: the source changed to %s while capturing %s - the capture switched to %s "
        "720x%d and runs on (the receiver took the new format), %llu ms",
        stdName(to), stdName(from), stdName(to), videoHeight(to, next.vbi),
        (unsigned long long)(GetTickCount64() - t0));
    return LiveSwitch::Done;
}

void CapturePin::inactive()
{
    running_ = false;
    monitorStop_ = true;
    if (monitor_.joinable())
        monitor_.join();
    {
        std::lock_guard<std::mutex> lk(typeLock_);
        if (typePending_) {   // a live switch with no sample delivered since
            freeMediaType(pendingType_);
            pendingType_ = AM_MEDIA_TYPE{};
            typePending_ = false;
        }
    }
    if (haveStatus_) {
        // the last thing this capture saw stays readable for a few
        // seconds: an application following the source (Vrecord) still
        // sees the new standard after the capture ended for it
        lastStatus_.tick = GetTickCount64();
        lastStatus_.streaming = 0;
        publishStatus(lastStatus_);
        haveStatus_ = false;
    }
    if (alloc_)
        alloc_->Decommit();   // a delivery waiting in GetBuffer returns
    if (streaming_) {
        auto s = filter_->heldSession();
        if (s) {
            if (filter_->kind() == Kind::Video)
                s->stopVideo();   // joins the delivery thread
            else
                s->stopAudio();
        }
        streaming_ = false;
        log("%s pin: delivered=%llu gaps=%llu refused=%llu no_buffer=%llu before_start=%llu",
            filter_->kind() == Kind::Video ? "video" : "audio",
            (unsigned long long)delivered_.load(), (unsigned long long)gaps_.load(),
            (unsigned long long)refused_.load(), (unsigned long long)noBuffer_.load(),
            (unsigned long long)early_.load());
    }
    if (clock_) {
        clock_->Release();
        clock_ = nullptr;
    }
}

void CapturePin::run(REFERENCE_TIME tStart, IReferenceClock *clock)
{
    if (clock_)
        clock_->Release();
    clock_ = clock;
    if (clock_)
        clock_->AddRef();
    tStart_ = tStart;
    first_ = true;
    running_ = true;
}

void CapturePin::pause()
{
    running_ = false;
}

REFERENCE_TIME CapturePin::streamNow()
{
    REFERENCE_TIME now = 0;
    if (clock_ && SUCCEEDED(clock_->GetTime(&now)))
        return now - tStart_;
    // no graph clock: our own monotonic time base
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (REFERENCE_TIME)((c.QuadPart / f.QuadPart) * 10000000LL +
                            (c.QuadPart % f.QuadPart) * 10000000LL / f.QuadPart);
}

// How long ago (100 ns units) a libgvusb2 bus time stamp was: what it took
// the data to reach this thread. 0 when the stamp is not known.
static REFERENCE_TIME busAge(int64_t t_ns)
{
    if (!t_ns)
        return 0;
    const int64_t d = gvusb2_now_ns() - t_ns;
    if (d < 0 || d > 2000000000LL)   // not a delivery delay
        return 0;
    return (REFERENCE_TIME)(d / 100);
}

void CapturePin::videoThunk(const gvusb2_frame *f, void *user)
{
    static_cast<CapturePin *>(user)->deliverVideo(f);
}

void CapturePin::audioThunk(const gvusb2_audio_chunk *a, void *user)
{
    static_cast<CapturePin *>(user)->deliverAudio(a);
}

void CapturePin::deliverVideo(const gvusb2_frame *f)
{
    if (!running_)
        return;
    IMediaSample *s = nullptr;
    if (FAILED(alloc_->GetBuffer(&s, nullptr, nullptr, 0)) || !s) {
        noBuffer_++;
        return;
    }
    BYTE *p = nullptr;
    s->GetPointer(&p);
    const long n = sampleBytes();
    if (!p || s->GetSize() < n) {
        s->Release();
        noBuffer_++;
        return;
    }
    const size_t have = f->len < (size_t)n ? f->len : (size_t)n;
    if (mode_.yuy2) {
        // UYVY (U Y0 V Y1) -> YUY2 (Y0 U Y1 V)
        const uint8_t *src = f->data;
        for (size_t i = 0; i + 1 < have; i += 2) {
            p[i] = src[i + 1];
            p[i + 1] = src[i];
        }
    } else {
        memcpy(p, f->data, have);
    }
    if (have < (size_t)n)   // cannot happen with a matching standard
        memset(p + have, 0, (size_t)n - have);
    s->SetActualDataLength(n);

    // stream time: the first frame anchored to the clock, then exactly one
    // frame period per frame the device completed (seq): constant frame
    // rate, gaps only where frames were really lost. The anchor is where
    // the frame was on the bus (its end at t_ns, its start one period
    // before), not the moment it reached this thread: that differs from
    // start to start and between the video and the audio pin, and it used
    // to move the two against each other by tens of ms.
    const LONGLONG num = mode_.std == GVUSB2_NTSC ? 30000 : 25;
    const LONGLONG den = mode_.std == GVUSB2_NTSC ? 1001 : 1;
    if (first_) {
        const REFERENCE_TIME now = streamNow(), age = busAge(f->t_ns);
        anchor_ = now - age - (10000000LL * den) / num;
        base_ = f->seq;
        disc_ = true;
        first_ = false;
        log("video pin: first frame at stream time %.1f ms, on the bus %.1f ms before: its start is %.1f ms",
            now / 1e4, age / 1e4, anchor_ / 1e4);
    } else if (f->seq != lastSeq_ + 1) {
        gaps_++;
    }
    lastSeq_ = f->seq;
    const uint64_t k = f->seq - base_;
    REFERENCE_TIME t0 = anchor_ + (REFERENCE_TIME)((k * 10000000ULL * (uint64_t)den) / (uint64_t)num);
    REFERENCE_TIME t1 =
        anchor_ + (REFERENCE_TIME)(((k + 1) * 10000000ULL * (uint64_t)den) / (uint64_t)num);
    if (t0 < 1) {
        // from before the stream's time zero (and 0 reads as "no time" to
        // ffmpeg): not part of the stream. Moving the anchor instead would
        // shift every frame against the audio.
        s->Release();
        early_++;
        return;
    }
    if (disc_) {
        s->SetDiscontinuity(TRUE);
        disc_ = false;
    }
    s->SetTime(&t0, &t1);
    LONGLONG m0 = (LONGLONG)k, m1 = (LONGLONG)k + 1;
    s->SetMediaTime(&m0, &m1);
    s->SetSyncPoint(TRUE);
    {
        // the first sample after a live PAL/NTSC switch says so (the
        // sample keeps a copy; the allocator clears it when it comes back)
        std::lock_guard<std::mutex> lk(typeLock_);
        if (typePending_) {
            s->SetMediaType(&pendingType_);
            freeMediaType(pendingType_);
            pendingType_ = AM_MEDIA_TYPE{};
            typePending_ = false;
        }
    }

    HRESULT hr = input_->Receive(s);
    s->Release();
    if (hr == S_OK)
        delivered_++;
    else
        refused_++;
}

void CapturePin::deliverAudio(const gvusb2_audio_chunk *a)
{
    if (!running_)
        return;
    IMediaSample *s = nullptr;
    if (FAILED(alloc_->GetBuffer(&s, nullptr, nullptr, 0)) || !s) {
        noBuffer_++;
        return;
    }
    BYTE *p = nullptr;
    s->GetPointer(&p);
    if (!p || s->GetSize() < (long)a->len) {
        s->Release();
        noBuffer_++;
        return;
    }
    memcpy(p, a->data, a->len);
    s->SetActualDataLength((long)a->len);

    const uint64_t frames = a->len / GVUSB2_AUDIO_FRAME;
    if (first_) {
        // as for video: the chunk's last sample was on the bus at t_ns,
        // its first one the chunk's length before that
        const REFERENCE_TIME now = streamNow(), age = busAge(a->t_ns);
        anchor_ = now - age - (REFERENCE_TIME)(frames * 10000000ULL / GVUSB2_AUDIO_RATE);
        base_ = a->pos;
        disc_ = true;
        first_ = false;
        log("audio pin: first chunk at stream time %.1f ms, on the bus %.1f ms before: its start is %.1f ms",
            now / 1e4, age / 1e4, anchor_ / 1e4);
    } else if (a->pos != lastSeq_) {
        gaps_++;   // silence filled in for lost packets keeps pos a clock
    }
    lastSeq_ = a->pos + frames;   // the next chunk's expected pos
    const uint64_t k = a->pos - base_;
    REFERENCE_TIME t0 = anchor_ + (REFERENCE_TIME)(k * 10000000ULL / GVUSB2_AUDIO_RATE);
    REFERENCE_TIME t1 =
        anchor_ + (REFERENCE_TIME)((k + frames) * 10000000ULL / GVUSB2_AUDIO_RATE);
    if (t0 < 1) {   // from before the stream's time zero, as for video
        s->Release();
        early_++;
        return;
    }
    if (disc_) {
        s->SetDiscontinuity(TRUE);
        disc_ = false;
    }
    s->SetTime(&t0, &t1);
    LONGLONG m0 = (LONGLONG)k, m1 = (LONGLONG)(k + frames);
    s->SetMediaTime(&m0, &m1);
    s->SetSyncPoint(TRUE);

    HRESULT hr = input_->Receive(s);
    s->Release();
    if (hr == S_OK)
        delivered_++;
    else
        refused_++;
}

// ====================================================================
// filter
// ====================================================================

CaptureFilter::CaptureFilter(Kind kind) : kind_(kind)
{
    pin_ = new CapturePin(this);
    ++g_objects;
}

CaptureFilter::~CaptureFilter()
{
    {
        std::lock_guard<std::recursive_mutex> lk(lock_);
        if (state_ != State_Stopped)
            Stop();
    }
    delete pin_;
    if (clock_)
        clock_->Release();
    session_.reset();
    --g_objects;
}

STDMETHODIMP CaptureFilter::QueryInterface(REFIID riid, void **ppv)
{
    if (!ppv)
        return E_POINTER;
    if (riid == IID_IUnknown || riid == IID_IPersist || riid == IID_IMediaFilter ||
        riid == IID_IBaseFilter)
        *ppv = static_cast<IBaseFilter *>(this);
    else if (riid == IID_IAMFilterMiscFlags)
        *ppv = static_cast<IAMFilterMiscFlags *>(this);
    else if (riid == IID_IPersistPropertyBag)
        *ppv = static_cast<IPersistPropertyBag *>(this);
    else if (riid == IID_IAMVideoProcAmp && kind_ == Kind::Video)
        *ppv = static_cast<IAMVideoProcAmp *>(this);
    else if (riid == IID_IAMAnalogVideoDecoder && kind_ == Kind::Video)
        *ppv = static_cast<IAMAnalogVideoDecoder *>(this);
    else if (riid == IID_IAMCrossbar && kind_ == Kind::Video)
        *ppv = static_cast<IAMCrossbar *>(this);
    else {
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG) CaptureFilter::AddRef() { return ++ref_; }

STDMETHODIMP_(ULONG) CaptureFilter::Release()
{
    long r = --ref_;
    if (!r)
        delete this;
    return r;
}

STDMETHODIMP CaptureFilter::GetClassID(CLSID *pClassID)
{
    if (!pClassID)
        return E_POINTER;
    *pClassID = kind_ == Kind::Video ? CLSID_GVUSB2Video : CLSID_GVUSB2Audio;
    return S_OK;
}

std::shared_ptr<Session> CaptureFilter::session(std::string *err)
{
    std::lock_guard<std::recursive_mutex> lk(lock_);
    if (!session_) {
        int code = 0;
        session_ = Session::acquire(err, &code);
    }
    return session_;
}

std::shared_ptr<Session> CaptureFilter::heldSession()
{
    std::lock_guard<std::recursive_mutex> lk(lock_);
    return session_;
}

gvusb2_standard CaptureFilter::defaultStandard()
{
    std::lock_guard<std::recursive_mutex> lk(lock_);
    if (detected_)
        return detectedStd_;
    gvusb2_standard s =
        readSetting(L"LastStandard", GVUSB2_PAL) == GVUSB2_NTSC ? GVUSB2_NTSC : GVUSB2_PAL;
    std::string err;
    auto sess = session(&err);
    if (sess) {
        gvusb2_standard found;
        const gvusb2_input in = loadInput();
        if (sess->detect(in, 1500, &found))
            s = found;
        else
            log("no locked signal on %s: offering %s (last used)", inputName(in), stdName(s));
    } else {
        log("cannot open the GV-USB2 to detect the standard (%s): offering %s",
            err.c_str(), stdName(s));
        // cached too: GetStreamCaps asks once per cap, and a busy stick
        // stays busy for this application's listing
    }
    detected_ = true;
    detectedStd_ = s;
    return s;
}

// -------------------------------------------------------- IMediaFilter

STDMETHODIMP CaptureFilter::Stop()
{
    std::lock_guard<std::recursive_mutex> lk(lock_);
    if (state_ != State_Stopped) {
        pin_->inactive();
        session_.reset();   // closes the stick unless the other filter holds it
        detected_ = false;
    }
    state_ = State_Stopped;
    return S_OK;
}

STDMETHODIMP CaptureFilter::Pause()
{
    std::lock_guard<std::recursive_mutex> lk(lock_);
    if (state_ == State_Stopped) {
        std::string err;
        HRESULT hr = pin_->active(&err);
        if (FAILED(hr)) {
            log("%s: cannot start: %s", kind_ == Kind::Video ? "video" : "audio", err.c_str());
            session_.reset();
            return hr;
        }
    } else if (state_ == State_Running) {
        pin_->pause();
    }
    state_ = State_Paused;
    return S_OK;
}

STDMETHODIMP CaptureFilter::Run(REFERENCE_TIME tStart)
{
    std::lock_guard<std::recursive_mutex> lk(lock_);
    if (state_ == State_Stopped) {
        HRESULT hr = Pause();
        if (FAILED(hr))
            return hr;
    }
    if (state_ != State_Running)
        pin_->run(tStart, clock_);
    state_ = State_Running;
    return S_OK;
}

STDMETHODIMP CaptureFilter::GetState(DWORD, FILTER_STATE *State)
{
    if (!State)
        return E_POINTER;
    std::lock_guard<std::recursive_mutex> lk(lock_);
    *State = state_;
    // a live source produces nothing while paused
    return state_ == State_Paused ? VFW_S_CANT_CUE : S_OK;
}

STDMETHODIMP CaptureFilter::SetSyncSource(IReferenceClock *pClock)
{
    std::lock_guard<std::recursive_mutex> lk(lock_);
    if (pClock)
        pClock->AddRef();
    if (clock_)
        clock_->Release();
    clock_ = pClock;
    return S_OK;
}

STDMETHODIMP CaptureFilter::GetSyncSource(IReferenceClock **pClock)
{
    if (!pClock)
        return E_POINTER;
    std::lock_guard<std::recursive_mutex> lk(lock_);
    *pClock = clock_;
    if (clock_)
        clock_->AddRef();
    return S_OK;
}

// --------------------------------------------------------- IBaseFilter

STDMETHODIMP CaptureFilter::EnumPins(IEnumPins **ppEnum)
{
    if (!ppEnum)
        return E_POINTER;
    *ppEnum = new (std::nothrow) PinEnum(this, pin_, 0);
    return *ppEnum ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP CaptureFilter::FindPin(LPCWSTR Id, IPin **ppPin)
{
    if (!Id || !ppPin)
        return E_POINTER;
    if (wcscmp(Id, kPinName)) {
        *ppPin = nullptr;
        return VFW_E_NOT_FOUND;
    }
    *ppPin = pin_;
    pin_->AddRef();
    return S_OK;
}

STDMETHODIMP CaptureFilter::QueryFilterInfo(FILTER_INFO *pInfo)
{
    if (!pInfo)
        return E_POINTER;
    std::lock_guard<std::recursive_mutex> lk(lock_);
    std::lock_guard<std::mutex> gl(graphLock_);
    wcsncpy(pInfo->achName, name_, MAX_FILTER_NAME - 1);
    pInfo->achName[MAX_FILTER_NAME - 1] = 0;
    pInfo->pGraph = graph_;
    if (graph_)
        graph_->AddRef();
    return S_OK;
}

IMediaEventSink *CaptureFilter::eventSink()
{
    std::lock_guard<std::mutex> gl(graphLock_);
    IMediaEventSink *sink = nullptr;
    if (!graph_ ||
        FAILED(graph_->QueryInterface(IID_IMediaEventSink, reinterpret_cast<void **>(&sink))))
        return nullptr;
    return sink;
}

STDMETHODIMP CaptureFilter::JoinFilterGraph(IFilterGraph *pGraph, LPCWSTR pName)
{
    std::lock_guard<std::recursive_mutex> lk(lock_);
    std::lock_guard<std::mutex> gl(graphLock_);
    graph_ = pGraph;
    if (pName) {
        wcsncpy(name_, pName, MAX_FILTER_NAME - 1);
        name_[MAX_FILTER_NAME - 1] = 0;
    } else {
        name_[0] = 0;
    }
    return S_OK;
}

STDMETHODIMP CaptureFilter::QueryVendorInfo(LPWSTR *pVendorInfo)
{
    if (!pVendorInfo)
        return E_POINTER;
    static const wchar_t v[] = L"GV-USB2-Universal (open source)";
    *pVendorInfo = static_cast<LPWSTR>(CoTaskMemAlloc(sizeof(v)));
    if (!*pVendorInfo)
        return E_OUTOFMEMORY;
    memcpy(*pVendorInfo, v, sizeof(v));
    return S_OK;
}

STDMETHODIMP_(ULONG) CaptureFilter::GetMiscFlags()
{
    return AM_FILTER_MISC_FLAGS_IS_SOURCE;
}

// ------------------------------------------------- IPersistPropertyBag

STDMETHODIMP CaptureFilter::InitNew() { return S_OK; }

// the device's moniker loads us: nothing to read (the input is a setting
// of its own since 2026-12-09, no longer one registered device per input)
STDMETHODIMP CaptureFilter::Load(IPropertyBag *pPropBag, IErrorLog *)
{
    return pPropBag ? S_OK : E_POINTER;
}

STDMETHODIMP CaptureFilter::Save(IPropertyBag *, BOOL, BOOL) { return E_NOTIMPL; }

// ----------------------------------------------------- IAMVideoProcAmp

STDMETHODIMP CaptureFilter::GetRange(LONG Property, LONG *pMin, LONG *pMax, LONG *pSteppingDelta,
                                     LONG *pDefault, LONG *pCapsFlags)
{
    if (!pMin || !pMax || !pSteppingDelta || !pDefault || !pCapsFlags)
        return E_POINTER;
    const ControlInfo *c = findControl(Property);
    if (!c)
        return E_PROP_ID_UNSUPPORTED;
    *pMin = c->min;
    *pMax = c->max;
    *pSteppingDelta = c->step;
    *pDefault = c->def;
    *pCapsFlags = VideoProcAmp_Flags_Manual;
    return S_OK;
}

STDMETHODIMP CaptureFilter::Set(LONG Property, LONG lValue, LONG Flags)
{
    const ControlInfo *c = findControl(Property);
    if (!c)
        return E_PROP_ID_UNSUPPORTED;
    if ((Flags & VideoProcAmp_Flags_Auto) || lValue < c->min || lValue > c->max)
        return E_INVALIDARG;
    const ControlValues before = loadControls();
    saveControl(Property, lValue);
    // a capture in this process takes it at once; one in another process
    // within 200 ms (its pin monitor reads the saved values)
    std::lock_guard<std::recursive_mutex> lk(lock_);
    gvusb2_standard capturing;
    if (session_ && pin_->capturingStandard(&capturing)) {
        const ControlValues after = loadControls();
        session_->applyControls(after, &before);
    }
    return S_OK;
}

STDMETHODIMP CaptureFilter::Get(LONG Property, LONG *lValue, LONG *Flags)
{
    if (!lValue || !Flags)
        return E_POINTER;
    const ControlInfo *c = findControl(Property);
    if (!c)
        return E_PROP_ID_UNSUPPORTED;
    const ControlValues values = loadControls();
    *lValue = values.v[c - &controlInfo(0)];
    *Flags = VideoProcAmp_Flags_Manual;
    return S_OK;
}

// ----------------------------------------------- IAMAnalogVideoDecoder

static LONG tvFormatOf(gvusb2_standard std)
{
    return std == GVUSB2_NTSC ? AnalogVideo_NTSC_M : AnalogVideo_PAL_B;
}

STDMETHODIMP CaptureFilter::get_AvailableTVFormats(LONG *lAnalogVideoStandard)
{
    if (!lAnalogVideoStandard)
        return E_POINTER;
    *lAnalogVideoStandard = AnalogVideo_NTSC_M | AnalogVideo_PAL_B;
    return S_OK;
}

// the standard to use from now on (the device takes it at the next start;
// with no size chosen the capture opens in what the source is anyway)
STDMETHODIMP CaptureFilter::put_TVFormat(LONG lAnalogVideoStandard)
{
    gvusb2_standard std;
    if (lAnalogVideoStandard & AnalogVideo_NTSC_Mask)
        std = GVUSB2_NTSC;
    else if (lAnalogVideoStandard & AnalogVideo_PAL_Mask)
        std = GVUSB2_PAL;
    else
        return E_INVALIDARG;
    std::lock_guard<std::recursive_mutex> lk(lock_);
    gvusb2_standard capturing;
    if (pin_->capturingStandard(&capturing))
        return capturing == std ? S_OK : VFW_E_NOT_STOPPED;
    SignalStatus status{};
    const bool fresh = readStatus(&status);
    if (fresh && status.streaming && status.pid != GetCurrentProcessId() &&
        status.standard != (DWORD)std)
        return VFW_E_NOT_STOPPED;   // another process captures: stop it first
    writeSetting(L"LastStandard", (DWORD)std);
    // the published standard follows at once, so a reader comparing the
    // detected standard with this one does not see the old one again
    status.tick = GetTickCount64();
    status.pid = GetCurrentProcessId();
    status.streaming = 0;
    status.standard = (DWORD)std;
    if (!fresh)
        status.present = status.locked = status.is50hz = status.raw = 0;
    publishStatus(status);
    log("standard set to %s", stdName(std));
    return S_OK;
}

STDMETHODIMP CaptureFilter::get_TVFormat(LONG *plAnalogVideoStandard)
{
    if (!plAnalogVideoStandard)
        return E_POINTER;
    std::lock_guard<std::recursive_mutex> lk(lock_);
    gvusb2_standard std;
    SignalStatus status;
    if (!pin_->capturingStandard(&std)) {
        // a capture running in another process: its standard. Else the one
        // the next open starts in: the last detection, the monitor's
        // follow of a change, put_TVFormat. (Before 2026-12-09 an ended
        // capture's standard was reported for 3 s: after the monitor ended
        // a stream for a PAL/NTSC change, an application comparing this
        // with the source saw the old standard and switched a second time.)
        if (readStatus(&status) && status.streaming)
            std = status.standard == GVUSB2_NTSC ? GVUSB2_NTSC : GVUSB2_PAL;
        else
            std = readSetting(L"LastStandard", GVUSB2_PAL) == GVUSB2_NTSC ? GVUSB2_NTSC : GVUSB2_PAL;
    }
    *plAnalogVideoStandard = tvFormatOf(std);
    return S_OK;
}

// only known while a capture runs (or for 3 s after): the stick is not
// opened to ask
STDMETHODIMP CaptureFilter::get_HorizontalLocked(LONG *plLocked)
{
    if (!plLocked)
        return E_POINTER;
    SignalStatus status;
    if (!readStatus(&status)) {
        *plLocked = 0;
        return HRESULT_FROM_WIN32(ERROR_NOT_READY);
    }
    *plLocked = status.locked ? 1 : 0;
    return S_OK;
}

STDMETHODIMP CaptureFilter::put_VCRHorizontalLocking(LONG) { return E_NOTIMPL; }
STDMETHODIMP CaptureFilter::get_VCRHorizontalLocking(LONG *) { return E_NOTIMPL; }

// the source's line count while locked (525 / 625), else the standard's
STDMETHODIMP CaptureFilter::get_NumberOfLines(LONG *plNumberOfLines)
{
    if (!plNumberOfLines)
        return E_POINTER;
    SignalStatus status;
    if (readStatus(&status) && status.locked) {
        *plNumberOfLines = status.is50hz ? 625 : 525;
        return S_OK;
    }
    LONG format = 0;
    get_TVFormat(&format);
    *plNumberOfLines = (format & AnalogVideo_NTSC_Mask) ? 525 : 625;
    return S_FALSE;   // not measured
}

STDMETHODIMP CaptureFilter::put_OutputEnable(LONG) { return E_NOTIMPL; }
STDMETHODIMP CaptureFilter::get_OutputEnable(LONG *) { return E_NOTIMPL; }

// --------------------------------------------------------- IAMCrossbar
//
// inputs 0 Composite, 1 S-Video; output 0 the video decoder

STDMETHODIMP CaptureFilter::get_PinCounts(long *OutputPinCount, long *InputPinCount)
{
    if (!OutputPinCount || !InputPinCount)
        return E_POINTER;
    *OutputPinCount = 1;
    *InputPinCount = 2;
    return S_OK;
}

STDMETHODIMP CaptureFilter::CanRoute(long OutputPinIndex, long InputPinIndex)
{
    return OutputPinIndex == 0 && (InputPinIndex == 0 || InputPinIndex == 1) ? S_OK : S_FALSE;
}

STDMETHODIMP CaptureFilter::Route(long OutputPinIndex, long InputPinIndex)
{
    if (CanRoute(OutputPinIndex, InputPinIndex) != S_OK)
        return E_INVALIDARG;
    const gvusb2_input input = InputPinIndex == 1 ? GVUSB2_SVIDEO : GVUSB2_COMPOSITE;
    if (input == loadInput())
        return S_OK;
    saveInput(input);
    // a capture in this process switches now; one in another process
    // within 200 ms (its pin monitor reads the saved input)
    std::lock_guard<std::recursive_mutex> lk(lock_);
    if (session_)
        session_->setInput(input);
    else
        log("input set to %s", inputName(input));
    return S_OK;
}

STDMETHODIMP CaptureFilter::get_IsRoutedTo(long OutputPinIndex, long *InputPinIndex)
{
    if (!InputPinIndex)
        return E_POINTER;
    if (OutputPinIndex != 0)
        return E_INVALIDARG;
    *InputPinIndex = loadInput() == GVUSB2_SVIDEO ? 1 : 0;
    return S_OK;
}

STDMETHODIMP CaptureFilter::get_CrossbarPinInfo(BOOL IsInputPin, long PinIndex,
                                                long *PinIndexRelated, long *PhysicalType)
{
    if (!PinIndexRelated || !PhysicalType)
        return E_POINTER;
    if (IsInputPin ? (PinIndex < 0 || PinIndex > 1) : PinIndex != 0)
        return E_INVALIDARG;
    *PinIndexRelated = -1;   // no audio pins: the audio is its own device
    *PhysicalType = !IsInputPin      ? PhysConn_Video_VideoDecoder
                    : PinIndex == 1 ? PhysConn_Video_SVideo
                                    : PhysConn_Video_Composite;
    return S_OK;
}

HRESULT createFilter(Kind kind, REFIID riid, void **ppv)
{
    auto *f = new (std::nothrow) CaptureFilter(kind);
    if (!f)
        return E_OUTOFMEMORY;
    HRESULT hr = f->QueryInterface(riid, ppv);
    f->Release();   // the QI reference, if any, keeps it
    return hr;
}

}  // namespace gv
