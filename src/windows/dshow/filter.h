// SPDX-License-Identifier: GPL-3.0-or-later
//
// gvusb2-dshow: the capture source filter (video or audio) and its single
// output pin. Written against the raw COM interfaces (no DirectShow base
// classes), following the contract ffmpeg's dshow input relies on:
//   - the pin answers IKsPropertySet AMPROPERTY_PIN_CATEGORY with
//     PIN_CATEGORY_CAPTURE and implements IAMStreamConfig;
//   - IAMStreamConfig::GetFormat gives the default (for video: the standard
//     detected on the input) when the application sets none;
//   - samples carry stream times; video times step by exactly one frame
//     period per frame the device completed (gaps only for real losses),
//     audio times by the sample count.
#pragma once

#include "controls.h"
#include "dshow-common.h"
#include "formats.h"
#include "session.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace gv {

enum class Kind { Video, Audio };

class CaptureFilter;

class CapturePin final : public IPin, public IAMStreamConfig, public IKsPropertySet {
public:
    explicit CapturePin(CaptureFilter *filter);
    ~CapturePin();

    // IUnknown: the pin lives as long as its filter
    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // IPin
    STDMETHODIMP Connect(IPin *pReceivePin, const AM_MEDIA_TYPE *pmt) override;
    STDMETHODIMP ReceiveConnection(IPin *pConnector, const AM_MEDIA_TYPE *pmt) override;
    STDMETHODIMP Disconnect() override;
    STDMETHODIMP ConnectedTo(IPin **pPin) override;
    STDMETHODIMP ConnectionMediaType(AM_MEDIA_TYPE *pmt) override;
    STDMETHODIMP QueryPinInfo(PIN_INFO *pInfo) override;
    STDMETHODIMP QueryDirection(PIN_DIRECTION *pPinDir) override;
    STDMETHODIMP QueryId(LPWSTR *Id) override;
    STDMETHODIMP QueryAccept(const AM_MEDIA_TYPE *pmt) override;
    STDMETHODIMP EnumMediaTypes(IEnumMediaTypes **ppEnum) override;
    STDMETHODIMP QueryInternalConnections(IPin **apPin, ULONG *nPin) override;
    STDMETHODIMP EndOfStream() override;
    STDMETHODIMP BeginFlush() override;
    STDMETHODIMP EndFlush() override;
    STDMETHODIMP NewSegment(REFERENCE_TIME tStart, REFERENCE_TIME tStop, double dRate) override;

    // IAMStreamConfig
    STDMETHODIMP SetFormat(AM_MEDIA_TYPE *pmt) override;
    STDMETHODIMP GetFormat(AM_MEDIA_TYPE **ppmt) override;
    STDMETHODIMP GetNumberOfCapabilities(int *piCount, int *piSize) override;
    STDMETHODIMP GetStreamCaps(int iIndex, AM_MEDIA_TYPE **ppmt, BYTE *pSCC) override;

    // IKsPropertySet
    STDMETHODIMP Set(REFGUID guidPropSet, DWORD dwPropID, LPVOID pInstanceData,
                     DWORD cbInstanceData, LPVOID pPropData, DWORD cbPropData) override;
    STDMETHODIMP Get(REFGUID guidPropSet, DWORD dwPropID, LPVOID pInstanceData,
                     DWORD cbInstanceData, LPVOID pPropData, DWORD cbPropData,
                     DWORD *pcbReturned) override;
    STDMETHODIMP QuerySupported(REFGUID guidPropSet, DWORD dwPropID,
                                DWORD *pTypeSupport) override;

    // ---- filter side (filter lock held)
    bool isConnected() const { return peer_ != nullptr; }
    HRESULT active(std::string *err);     // Stopped -> Paused: allocator + device
    void inactive();                      // -> Stopped
    void run(REFERENCE_TIME tStart, IReferenceClock *clock);
    void pause();                         // Running -> Paused: stop delivering

private:
    // ---- library threads
    static void videoThunk(const gvusb2_frame *f, void *user);
    static void audioThunk(const gvusb2_audio_chunk *a, void *user);
    void deliverVideo(const gvusb2_frame *f);
    void deliverAudio(const gvusb2_audio_chunk *a);
    REFERENCE_TIME streamNow();

    // while streaming: every 200 ms, the device's health and (video) the
    // source's standard; ends the application's stream (EC_ERRORABORT to
    // the graph) when the stick is gone, or when the source changed
    // standard and the receiver does not take the other format
    void monitorLoop(std::shared_ptr<Session> s);
    void endStream(HRESULT why);
    // the source changed between PAL and NTSC while capturing: when the
    // receiver accepts the other format (IPin::QueryAccept - ffmpeg-ma's
    // dshow input with allow_format_change, e.g. Vrecord's preview) the
    // device switches and the graph runs on, the first sample of the new
    // standard carrying the new media type (a DirectShow dynamic format
    // change). Otherwise the stream ends as before and the application
    // reopens it.
    enum class LiveSwitch { Done, NotAccepted, Failed };
    LiveSwitch switchStandardLive(const std::shared_ptr<Session> &s, gvusb2_standard to);
    std::mutex typeLock_;
    AM_MEDIA_TYPE pendingType_{};     // for the next sample (under typeLock_)
    bool typePending_ = false;
    std::thread monitor_;
    std::atomic<bool> monitorStop_{false};
    SignalStatus lastStatus_{};       // published by the monitor (video)
    bool haveStatus_ = false;

public:
    // the standard this pin captures, if it is capturing video now
    bool capturingStandard(gvusb2_standard *out) const;

    std::vector<AM_MEDIA_TYPE> offeredTypes();   // caller frees each
    HRESULT tryConnect(IPin *receiver, const AM_MEDIA_TYPE *mt);
    HRESULT decideAllocator(IMemInputPin *mip, const AM_MEDIA_TYPE *mt);
    HRESULT currentType(AM_MEDIA_TYPE *mt);      // connected / set / default
    long sampleBytes() const;

    CaptureFilter *filter_;
    IPin *peer_ = nullptr;
    IMemInputPin *input_ = nullptr;
    IMemAllocator *alloc_ = nullptr;
    AM_MEDIA_TYPE mt_{};          // connection type (valid while connected)
    VideoMode mode_{};            // connected video mode

    bool formatSet_ = false;      // IAMStreamConfig::SetFormat was called
    VideoMode setMode_{};

    bool streaming_ = false;      // device stream started (Paused/Running)

    // delivery state (written under the filter lock while the device
    // stream delivers nothing to us: before 'running_' turns true)
    std::atomic<bool> running_{false};
    IReferenceClock *clock_ = nullptr;
    REFERENCE_TIME tStart_ = 0;
    bool first_ = true;
    bool disc_ = false;           // the next sample delivered starts the stream
    REFERENCE_TIME anchor_ = 0;   // stream time of the first sample
    uint64_t base_ = 0;           // seq / sample position of the first one
    uint64_t lastSeq_ = 0;
    std::atomic<uint64_t> delivered_{0}, gaps_{0}, refused_{0}, noBuffer_{0}, early_{0};
};

class CaptureFilter final : public IBaseFilter, public IAMFilterMiscFlags,
                            public IPersistPropertyBag, public IAMVideoProcAmp,
                            public IAMAnalogVideoDecoder, public IAMCrossbar {
public:
    explicit CaptureFilter(Kind kind);
    ~CaptureFilter();

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // IPersist (also IPersistPropertyBag's)
    STDMETHODIMP GetClassID(CLSID *pClassID) override;

    // IMediaFilter
    STDMETHODIMP Stop() override;
    STDMETHODIMP Pause() override;
    STDMETHODIMP Run(REFERENCE_TIME tStart) override;
    STDMETHODIMP GetState(DWORD dwMilliSecsTimeout, FILTER_STATE *State) override;
    STDMETHODIMP SetSyncSource(IReferenceClock *pClock) override;
    STDMETHODIMP GetSyncSource(IReferenceClock **pClock) override;

    // IBaseFilter
    STDMETHODIMP EnumPins(IEnumPins **ppEnum) override;
    STDMETHODIMP FindPin(LPCWSTR Id, IPin **ppPin) override;
    STDMETHODIMP QueryFilterInfo(FILTER_INFO *pInfo) override;
    STDMETHODIMP JoinFilterGraph(IFilterGraph *pGraph, LPCWSTR pName) override;
    STDMETHODIMP QueryVendorInfo(LPWSTR *pVendorInfo) override;

    // IAMFilterMiscFlags
    STDMETHODIMP_(ULONG) GetMiscFlags() override;

    // IPersistPropertyBag
    STDMETHODIMP InitNew() override;
    STDMETHODIMP Load(IPropertyBag *pPropBag, IErrorLog *pErrorLog) override;
    STDMETHODIMP Save(IPropertyBag *pPropBag, BOOL fClearDirty, BOOL fSaveAllProperties) override;

    // IAMVideoProcAmp (video): brightness, contrast, hue, saturation,
    // sharpness - saved for every process, applied live by the capturing
    // one (controls.h). Never opens the stick.
    STDMETHODIMP GetRange(LONG Property, LONG *pMin, LONG *pMax, LONG *pSteppingDelta,
                          LONG *pDefault, LONG *pCapsFlags) override;
    STDMETHODIMP Set(LONG Property, LONG lValue, LONG Flags) override;
    STDMETHODIMP Get(LONG Property, LONG *lValue, LONG *Flags) override;

    // IAMAnalogVideoDecoder (video): PAL / NTSC; the standard and the lock
    // come from the capturing process's status (controls.h). Never opens
    // the stick.
    STDMETHODIMP get_AvailableTVFormats(LONG *lAnalogVideoStandard) override;
    STDMETHODIMP put_TVFormat(LONG lAnalogVideoStandard) override;
    STDMETHODIMP get_TVFormat(LONG *plAnalogVideoStandard) override;
    STDMETHODIMP get_HorizontalLocked(LONG *plLocked) override;
    STDMETHODIMP put_VCRHorizontalLocking(LONG lVCRHorizontalLocking) override;
    STDMETHODIMP get_VCRHorizontalLocking(LONG *plVCRHorizontalLocking) override;
    STDMETHODIMP get_NumberOfLines(LONG *plNumberOfLines) override;
    STDMETHODIMP put_OutputEnable(LONG lOutputEnable) override;
    STDMETHODIMP get_OutputEnable(LONG *plOutputEnable) override;

    // IAMCrossbar (video): the input, Composite or S-Video, routed to the
    // decoder - one device with two inputs. Saved for every process and
    // switched live by the capturing one (controls.h). Never opens the
    // stick. (Found by QueryInterface on this filter; ffmpeg's
    // -crossbar_video_input_pin_number looks for a separate upstream
    // crossbar filter and does not see it.)
    STDMETHODIMP get_PinCounts(long *OutputPinCount, long *InputPinCount) override;
    STDMETHODIMP CanRoute(long OutputPinIndex, long InputPinIndex) override;
    STDMETHODIMP Route(long OutputPinIndex, long InputPinIndex) override;
    STDMETHODIMP get_IsRoutedTo(long OutputPinIndex, long *InputPinIndex) override;
    STDMETHODIMP get_CrossbarPinInfo(BOOL IsInputPin, long PinIndex, long *PinIndexRelated,
                                     long *PhysicalType) override;

    // ---- for the pin
    Kind kind() const { return kind_; }
    // the input to capture from: the one saved for every application
    gvusb2_input input() const { return loadInput(); }
    std::recursive_mutex &lock() { return lock_; }
    FILTER_STATE state() const { return state_; }
    // the graph's event sink (AddRef'd) or null
    IMediaEventSink *eventSink();
    // the open device (opened on first use; null + *err on failure)
    std::shared_ptr<Session> session(std::string *err);
    // the device if this filter already holds it (never opens it)
    std::shared_ptr<Session> heldSession();
    // the standard to offer when the application chose none
    gvusb2_standard defaultStandard();

private:
    std::atomic<long> ref_{1};
    Kind kind_;
    std::recursive_mutex lock_;
    FILTER_STATE state_ = State_Stopped;
    IReferenceClock *clock_ = nullptr;
    IFilterGraph *graph_ = nullptr;   // not AddRef'd (the graph owns us)
    std::mutex graphLock_;            // graph_ only: the pin's monitor thread
                                      // reads it while Stop() holds lock_
    wchar_t name_[MAX_FILTER_NAME] = {};
    CapturePin *pin_;
    std::shared_ptr<Session> session_;
    bool detected_ = false;
    gvusb2_standard detectedStd_ = GVUSB2_PAL;
};

// IClassFactory::CreateInstance helper
HRESULT createFilter(Kind kind, REFIID riid, void **ppv);

}  // namespace gv
