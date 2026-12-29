// SPDX-License-Identifier: GPL-3.0-or-later
//
// gvusb2-dshow: the media types and stream caps the pins offer.
//
// Video: 720x576 @ 25 (PAL, 50i) and 720x480 @ 29.97 (NTSC, 59.94i),
// UYVY (the wire format, no conversion) and YUY2 (byte-swapped, for
// applications that only take YUY2), each as VIDEOINFOHEADER2 (interlace
// flags: top field first; colour: BT.601 limited range, PAL / SMPTE-C
// primaries, MPEG-2 chroma siting) and as plain VIDEOINFOHEADER for older
// applications. Picture aspect 4:3.
// The VBI frame: the same picture with 32 rows of raw VBI on top,
// 720x608 (PAL) and 720x512 (NTSC), the D-10 / IMX rasters (gvusb2.h,
// gvusb2_set_vbi). Offered after every plain type, so an application that
// names no size still gets the picture; picture aspect 24:19 / 5:4 (the
// pixel aspect stays 16:15 / 8:9).
// Audio: PCM, 48000 Hz, 16-bit, stereo.
#pragma once

#include "dshow-common.h"
#include "gvusb2.h"

namespace gv {

struct VideoMode {
    gvusb2_standard std;
    bool yuy2;          // false = UYVY (native)
    bool vih2;          // false = VIDEOINFOHEADER
    bool vbi = false;   // true = the VBI frame (720x608 / 720x512)
};

int videoModeCount();
VideoMode videoModeAt(int i);   // VIH2 first, so ffmpeg prefers them
// the same list with 'first' as the first standard of every pair: ffmpeg
// asked for a pixel format but no size takes the first matching cap
VideoMode videoModeAt(int i, gvusb2_standard first);

// frame height: 576 / 480, with the VBI rows 608 / 512
int videoHeight(gvusb2_standard std, bool vbi);
// frame period in 100 ns units, rounded (PAL 400000, NTSC 333667)
REFERENCE_TIME videoPeriod(gvusb2_standard std);

HRESULT fillVideoType(const VideoMode &m, AM_MEDIA_TYPE *mt);   // allocs pbFormat
void fillVideoCaps(const VideoMode &m, VIDEO_STREAM_CONFIG_CAPS *caps);
// does mt describe one of our video modes? (fully specified types only)
bool matchVideoType(const AM_MEDIA_TYPE *mt, VideoMode *out);

HRESULT fillAudioType(AM_MEDIA_TYPE *mt);
void fillAudioCaps(AUDIO_STREAM_CONFIG_CAPS *caps);
bool matchAudioType(const AM_MEDIA_TYPE *mt);

// a possibly partial type (GUID_NULL = any) against a full one of ours
bool partialMatch(const AM_MEDIA_TYPE *ours, const AM_MEDIA_TYPE *want);

const char *stdName(gvusb2_standard std);

}  // namespace gv
