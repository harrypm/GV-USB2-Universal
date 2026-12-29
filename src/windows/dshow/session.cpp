// SPDX-License-Identifier: GPL-3.0-or-later
//
// gvusb2-dshow: the process's open GV-USB2 (see session.h).
#include "session.h"

#include "controls.h"
#include "formats.h"

#include <cstdio>

namespace gv {

// guards g_session and the open / close of the device, so a new open
// never races the close of the previous session (WinUSB is exclusive)
static std::mutex g_session_mutex;
static std::weak_ptr<Session> g_session;

static std::string fmt(const char *what, int code, gvusb2_ctx *ctx)
{
    char b[512];
    if (ctx)
        snprintf(b, sizeof(b), "%s: %s (%s)", what, gvusb2_strerror(code),
                 gvusb2_last_error(ctx));
    else
        snprintf(b, sizeof(b), "%s: %s", what, gvusb2_strerror(code));
    return b;
}

const char *lockName(gvusb2_audio_lock mode)
{
    return mode == GVUSB2_AUDIO_LOCK_RESAMPLE ? "resample"
           : mode == GVUSB2_AUDIO_LOCK_SLIP   ? "slip"
                                              : "off";
}

const char *lockState(int state)
{
    return state == 2 ? "locked" : state == 1 ? "acquiring" : "measuring / no video";
}

std::shared_ptr<Session> Session::acquire(std::string *err, int *code)
{
    std::lock_guard<std::mutex> lk(g_session_mutex);
    if (auto s = g_session.lock())
        return s;

    // timings in the log: an open is part of every preview start and every
    // PAL/NTSC follow (GetTickCount64: ~16 ms steps)
    const ULONGLONG t0 = GetTickCount64();
    gvusb2_ctx *c = nullptr;
    int r = gvusb2_open(&c);
    if (r) {
        *err = fmt("open", r, nullptr);
        *code = r;
        log("%s", err->c_str());
        return nullptr;
    }
    const ULONGLONG t1 = GetTickCount64();
    const gvusb2_standard std =
        readSetting(L"LastStandard", GVUSB2_PAL) == GVUSB2_NTSC ? GVUSB2_NTSC : GVUSB2_PAL;
    const gvusb2_input input = loadInput();
    r = gvusb2_setup(c, std, input);
    if (r) {
        *err = fmt("setup", r, c);
        *code = r;
        log("%s", err->c_str());
        gvusb2_close(c);
        return nullptr;
    }
    // the controls saved by any application (IAMVideoProcAmp)
    const ControlValues saved = loadControls();
    gv::applyControls(c, saved, nullptr);
    std::shared_ptr<Session> s(new Session());
    s->ctx_ = c;
    s->std_ = std;
    s->input_ = input;
    g_session = s;
    log("GV-USB2 opened and set up (%s, %s; brightness %ld contrast %ld hue %ld "
        "saturation %ld sharpness %ld; open %llu ms, setup %llu ms)",
        stdName(std), inputName(input), saved.v[0], saved.v[1], saved.v[2], saved.v[3],
        saved.v[4], (unsigned long long)(t1 - t0), (unsigned long long)(GetTickCount64() - t1));
    return s;
}

Session::~Session()
{
    std::lock_guard<std::mutex> lk(g_session_mutex);
    gvusb2_close(ctx_);   // stops anything still running
    log("GV-USB2 closed");
}

bool Session::detect(gvusb2_input input, int timeout_ms, gvusb2_standard *out)
{
    std::lock_guard<std::mutex> lk(m_);
    if (video_) {
        *out = std_;
        return true;
    }
    if (input != input_) {
        int r = gvusb2_set_input(ctx_, input);
        if (r) {
            log("detect: input %s: %s", inputName(input), gvusb2_strerror(r));
            return false;
        }
        input_ = input;
    }
    gvusb2_standard s;
    int r = gvusb2_detect_standard(ctx_, timeout_ms, &s);
    if (r) {
        log("detect (%s): %s (%s)", inputName(input), gvusb2_strerror(r),
            gvusb2_last_error(ctx_));
        return false;
    }
    writeSetting(L"LastStandard", (DWORD)s);
    log("detect (%s): %s source", inputName(input), stdName(s));
    *out = s;
    return true;
}

int Session::startVideo(gvusb2_standard std, bool vbi, gvusb2_input input,
                        gvusb2_frame_ex_cb cb, void *user, std::string *err)
{
    std::lock_guard<std::mutex> lk(m_);
    int r;

    if (video_) {
        *err = "video already running";
        return GVUSB2_ERR_BUSY;
    }
    const ULONGLONG t0 = GetTickCount64();
    // the frame mode first: gvusb2_set_standard below then writes the new
    // standard's window for that mode (both changing costs one extra round
    // of register writes, before the stream starts)
    if (vbi != vbi_) {
        r = gvusb2_set_vbi(ctx_, vbi ? 1 : 0);
        if (r) {
            *err = fmt("VBI frame mode", r, ctx_);
            return r;
        }
        vbi_ = vbi;
        log("VBI frame mode %s (%s 720x%d)", vbi ? "on" : "off", stdName(std),
            videoHeight(std, vbi));
    }
    if (std != std_) {
        r = gvusb2_set_standard(ctx_, std);
        if (r) {
            *err = fmt("set standard", r, ctx_);
            return r;
        }
        std_ = std;
    }
    if (input != input_) {
        r = gvusb2_set_input(ctx_, input);
        if (r) {
            *err = fmt("set input", r, ctx_);
            return r;
        }
        input_ = input;
    }
    r = gvusb2_start_streaming_ex(ctx_, cb, user);
    if (r) {
        *err = fmt("start video", r, ctx_);
        return r;
    }
    video_ = true;
    const unsigned long long took = (unsigned long long)(GetTickCount64() - t0);

    gvusb2_signal sig;
    if (gvusb2_get_signal(ctx_, &sig) == GVUSB2_OK) {
        if (!sig.present)
            log("video started (%s, %s) in %llu ms: NO SIGNAL on the input (STATUS1=0x%02x)",
                stdName(std), inputName(input), took, sig.raw);
        else if (!sig.locked)
            log("video started (%s, %s) in %llu ms: signal present but not locked "
                "(STATUS1=0x%02x)",
                stdName(std), inputName(input), took, sig.raw);
        else if (sig.is_50hz != (std == GVUSB2_PAL))
            log("video started (%s, %s) in %llu ms: WARNING the source is %s - the picture "
                "will not fill the frame; choose %s",
                stdName(std), inputName(input), took,
                sig.is_50hz ? "50 Hz (PAL)" : "60 Hz (NTSC)",
                vbi_ ? (sig.is_50hz ? "720x608 @ 25" : "720x512 @ 29.97")
                     : (sig.is_50hz ? "720x576 @ 25" : "720x480 @ 29.97"));
        else
            log("video started (%s, %s) in %llu ms: signal locked", stdName(std),
                inputName(input), took);
    }
    return GVUSB2_OK;
}

gvusb2_input Session::input()
{
    std::lock_guard<std::mutex> lk(m_);
    return input_;
}

int Session::setInput(gvusb2_input input)
{
    std::lock_guard<std::mutex> lk(m_);
    if (input == input_)
        return GVUSB2_OK;
    const int r = gvusb2_set_input(ctx_, input);
    if (r) {
        log("input %s: %s (%s)", inputName(input), gvusb2_strerror(r), gvusb2_last_error(ctx_));
        return r;
    }
    log("input switched to %s%s", inputName(input), video_ ? " while capturing" : "");
    input_ = input;
    return GVUSB2_OK;
}

void Session::stopVideo()
{
    std::lock_guard<std::mutex> lk(m_);
    if (!video_)
        return;
    gvusb2_stop_streaming(ctx_);
    video_ = false;
    gvusb2_stats st;
    gvusb2_get_stats(ctx_, &st);
    log("video stopped: frames=%llu dropped=%llu partial=%llu desyncs=%llu overflows=%llu "
        "iso_err=%llu urb_err=%llu",
        (unsigned long long)st.frames, (unsigned long long)st.cb_dropped,
        (unsigned long long)st.partial, (unsigned long long)st.desyncs,
        (unsigned long long)st.overflows, (unsigned long long)st.iso_errors,
        (unsigned long long)st.urb_errors);
}

int Session::startAudio(size_t chunk_bytes, gvusb2_audio_cb cb, void *user, std::string *err)
{
    std::lock_guard<std::mutex> lk(m_);
    if (audio_) {
        *err = "audio already running";
        return GVUSB2_ERR_BUSY;
    }
    const DWORD want = readSetting(L"AudioLock", 1);   // absent: resample
    gvusb2_audio_set_lock(ctx_, want == 1   ? GVUSB2_AUDIO_LOCK_RESAMPLE
                                : want == 2 ? GVUSB2_AUDIO_LOCK_SLIP
                                            : GVUSB2_AUDIO_LOCK_OFF);
    int r = gvusb2_audio_start(ctx_, chunk_bytes, cb, user);
    if (r) {
        *err = fmt("start audio", r, ctx_);
        return r;
    }
    audio_ = true;
    gvusb2_audio_lock_stats ls;
    gvusb2_get_audio_lock_stats(ctx_, &ls);
    log("audio started (48 kHz, 16-bit, stereo, %u-byte chunks; lock to the video clock: %s)",
        (unsigned)chunk_bytes, lockName(ls.mode));
    return GVUSB2_OK;
}

void Session::audioLock(gvusb2_audio_lock_stats *out)
{
    gvusb2_get_audio_lock_stats(ctx_, out);
}

int Session::health()
{
    return gvusb2_check_stream(ctx_);
}

int Session::signal(gvusb2_signal *out)
{
    return gvusb2_get_signal(ctx_, out);
}

void Session::applyControls(const ControlValues &values, const ControlValues *previous)
{
    gv::applyControls(ctx_, values, previous);
}

void Session::stopAudio()
{
    std::lock_guard<std::mutex> lk(m_);
    if (!audio_)
        return;
    gvusb2_audio_stop(ctx_);
    audio_ = false;
    gvusb2_audio_stats st;
    gvusb2_get_audio_stats(ctx_, &st);
    log("audio stopped: bytes=%llu iso_err=%llu overruns=%llu odd=%llu holes=%llu (%.1f ms of silence put in)",
        (unsigned long long)st.bytes, (unsigned long long)st.iso_errors,
        (unsigned long long)st.overruns, (unsigned long long)st.odd_packets,
        (unsigned long long)st.holes, (double)st.hole_frames * 1000.0 / GVUSB2_AUDIO_RATE);
    gvusb2_audio_lock_stats ls;
    gvusb2_get_audio_lock_stats(ctx_, &ls);
    if (ls.mode != GVUSB2_AUDIO_LOCK_OFF)
        log("audio lock (%s) at the stop: %s, ratio %+.1f ppm, error %+.3f ms, in=%llu out=%llu "
            "frames, slips=%llu, resyncs=%llu",
            lockName(ls.mode), lockState(ls.state), ls.ratio_ppm, ls.error_ms,
            (unsigned long long)ls.in_frames, (unsigned long long)ls.out_frames,
            (unsigned long long)ls.slips, (unsigned long long)ls.resyncs);
}

}  // namespace gv
