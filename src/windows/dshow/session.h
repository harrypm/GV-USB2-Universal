// SPDX-License-Identifier: GPL-3.0-or-later
//
// gvusb2-dshow: the process's open GV-USB2.
//
// WinUSB gives one process the device at a time, and inside a process the
// video and the audio filter (ffmpeg -i video=..:audio=.. builds both in
// one graph) must share it: the first filter to need the stick opens it,
// the last one to let go closes it. Calls are serialised here, so the two
// filters may start and stop in any order.
#pragma once

#include "controls.h"
#include "dshow-common.h"
#include "gvusb2.h"

#include <memory>
#include <mutex>
#include <string>

namespace gv {

// for the log
const char *lockName(gvusb2_audio_lock mode);
const char *lockState(int state);

class Session {
public:
    // the open device, opened (and set up) by the first caller; null on
    // failure, with the reason in *err and the libgvusb2 code in *code
    static std::shared_ptr<Session> acquire(std::string *err, int *code);
    ~Session();

    Session(const Session &) = delete;
    Session &operator=(const Session &) = delete;

    // the standard of the signal on 'input', waiting up to timeout_ms for
    // lock; false if nothing locked (the caller falls back). While video
    // streams, the streaming standard.
    bool detect(gvusb2_input input, int timeout_ms, gvusb2_standard *out);

    // vbi: the VBI frame (720x608 / 720x512, gvusb2_set_vbi) instead of
    // the picture alone; the setting stays with the device until changed
    int startVideo(gvusb2_standard std, bool vbi, gvusb2_input input, gvusb2_frame_ex_cb cb,
                   void *user, std::string *err);
    void stopVideo();
    // The audio is locked to the video clock as the setting AudioLock
    // (HKCU\Software\GV-USB2-Universal, DWORD) says: 0 = off, 1 = resample
    // (also when the value is absent), 2 = slip; the environment variable
    // GVUSB2_AUDIO_LOCK overrides it (libgvusb2, docs/AV-LOCK.md).
    int startAudio(size_t chunk_bytes, gvusb2_audio_cb cb, void *user, std::string *err);
    void stopAudio();
    // the lock's state (mode OFF when it is not in use)
    void audioLock(gvusb2_audio_lock_stats *out);

    // while streaming (no session lock: libgvusb2 serialises its I2C):
    // GVUSB2_OK, GVUSB2_ERR_DISCONNECTED (unplugged) or GVUSB2_ERR_USB
    // (every transfer died)
    int health();
    int signal(gvusb2_signal *out);
    // decoder controls (live while streaming); 'previous' null = all
    void applyControls(const ControlValues &values, const ControlValues *previous);
    // the input in use, and a switch to another (also while video streams:
    // the decoder relocks, the raster stays)
    gvusb2_input input();
    int setInput(gvusb2_input input);

private:
    Session() = default;

    std::mutex m_;
    gvusb2_ctx *ctx_ = nullptr;
    gvusb2_standard std_ = GVUSB2_PAL;
    gvusb2_input input_ = GVUSB2_COMPOSITE;
    bool vbi_ = false;   // the VBI frame mode set on the device
    bool video_ = false;
    bool audio_ = false;
};

}  // namespace gv
